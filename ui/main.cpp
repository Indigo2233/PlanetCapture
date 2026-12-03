#include "main_window.hpp"
#include "plate_solve_replay.hpp"
#include "preview_access_security.hpp"
#include "preview_stream_panel.hpp"
#include <QCheckBox>
#include <QLineEdit>
#include <QSslSocket>
#include <QSslConfiguration>
#include "ascom_device_client.hpp"
#include "ascom_device_session.hpp"
#include "planetcapture/core/logging.hpp"
#include "planetcapture/core/version.hpp"

// Keep this translation unit rebuilt with the complete MainWindow definition:
// it owns the top-level object allocation and therefore must use the same class
// size as main_window.cpp after new persistent controls are added.

#include <QApplication>
#include <QFileInfo>
#include <QFont>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSettings>
#include <QStringList>
#include <QSysInfo>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>

namespace {

LONG WINAPI writeCrashTrace(EXCEPTION_POINTERS* exception)
{
    const auto tracePath = qEnvironmentVariable(
        "PLANETCAPTURE_CRASH_TRACE").trimmed();
    if (tracePath.isEmpty() || !exception || !exception->ContextRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    std::ofstream trace(
        std::filesystem::path(tracePath.toStdWString()),
        std::ios::out | std::ios::app);
    if (!trace) return EXCEPTION_CONTINUE_SEARCH;
    trace << "exception=0x" << std::hex
          << exception->ExceptionRecord->ExceptionCode << std::dec << '\n';

    const auto process = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    if (!SymInitialize(process, nullptr, TRUE)) {
        trace << "SymInitialize failed=" << GetLastError() << '\n';
        return EXCEPTION_CONTINUE_SEARCH;
    }
    CONTEXT context = *exception->ContextRecord;
    STACKFRAME64 frame{};
#if defined(_M_X64)
    constexpr DWORD machine = IMAGE_FILE_MACHINE_AMD64;
    frame.AddrPC.Offset = context.Rip;
    frame.AddrFrame.Offset = context.Rbp;
    frame.AddrStack.Offset = context.Rsp;
#elif defined(_M_IX86)
    constexpr DWORD machine = IMAGE_FILE_MACHINE_I386;
    frame.AddrPC.Offset = context.Eip;
    frame.AddrFrame.Offset = context.Ebp;
    frame.AddrStack.Offset = context.Esp;
#endif
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Mode = AddrModeFlat;

    std::array<std::byte, sizeof(SYMBOL_INFO) + MAX_SYM_NAME> symbolStorage{};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(symbolStorage.data());
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = MAX_SYM_NAME;
    for (int depth = 0; depth < 96 && frame.AddrPC.Offset != 0; ++depth) {
        DWORD64 displacement = 0;
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD lineDisplacement = 0;
        trace << '#' << depth << " 0x" << std::hex << frame.AddrPC.Offset
              << std::dec;
        if (SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol)) {
            trace << ' ' << symbol->Name << "+0x" << std::hex
                  << displacement << std::dec;
        }
        if (SymGetLineFromAddr64(
                process, frame.AddrPC.Offset, &lineDisplacement, &line)) {
            trace << " " << line.FileName << ':' << line.LineNumber;
        }
        trace << '\n';
        if (!StackWalk64(machine, process, GetCurrentThread(), &frame, &context,
                         nullptr, SymFunctionTableAccess64, SymGetModuleBase64,
                         nullptr)) {
            break;
        }
    }
    SymCleanup(process);
    trace.flush();
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace
#endif

int main(int argc, char* argv[])
{
    QApplication application(argc, argv);
    // Must run before any QSslSocket or HTTPS download initializes its backend.
    // Public preview fails closed if the bundled safe backend is unavailable.
    planetcapture::ui::initializePreviewTls();
#ifdef _WIN32
    if (!qEnvironmentVariable("PLANETCAPTURE_CRASH_TRACE").trimmed().isEmpty()) {
        SetUnhandledExceptionFilter(writeCrashTrace);
    }
#endif
    QApplication::setApplicationName(QString::fromLatin1(
        planetcapture::kApplicationName.data(),
        static_cast<qsizetype>(planetcapture::kApplicationName.size())));
    QApplication::setApplicationVersion(QString::fromLatin1(
        planetcapture::kApplicationVersion.data(),
        static_cast<qsizetype>(planetcapture::kApplicationVersion.size())));
    QApplication::setOrganizationName("PlanetCapture");
    const QString isolatedSettingsDirectory =
        qEnvironmentVariable("PLANETCAPTURE_TEST_SETTINGS_DIRECTORY").trimmed();
    if (!isolatedSettingsDirectory.isEmpty()) {
        QDir().mkpath(isolatedSettingsDirectory);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           isolatedSettingsDirectory);
    }
    // Headless/software smoke runs may execute alongside the observer's live
    // instance.  Keep their log and rotation files in the isolated settings
    // directory as well so two processes never rename/write one log at once.
    QString logDirectory = isolatedSettingsDirectory.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
        : isolatedSettingsDirectory;
    if (logDirectory.isEmpty() || !QDir().mkpath(logDirectory)) {
        logDirectory = QStandardPaths::writableLocation(QStandardPaths::TempLocation) +
                       QStringLiteral("/PlanetCapture");
        QDir().mkpath(logDirectory);
    }
    planetcapture::Logger::instance().setFile(
        std::filesystem::path((logDirectory + QStringLiteral("/planetcapture.log")).toStdWString()));
    planetcapture::Logger::instance().write(
        planetcapture::LogLevel::Info, "application",
        QStringLiteral("PlanetCapture %1 starting; Qt=%2 OS=%3 arch=%4 pid=%5")
            .arg(QCoreApplication::applicationVersion(), QString::fromLatin1(qVersion()),
                 QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture())
            .arg(QCoreApplication::applicationPid())
            .toStdString());

    QFont appFont = application.font();
    appFont.setFamilies({"Microsoft YaHei UI", "Microsoft YaHei", "Segoe UI"});
    appFont.setPointSize(10);
    application.setFont(appFont);

    const auto arguments = application.arguments();
    if (arguments.value(1) == "--replay-plate-solve") {
        if (isolatedSettingsDirectory.isEmpty() || arguments.size() != 4) return 2;
        return planetcapture::ui::replayPlateSolve(arguments.at(2), arguments.at(3));
    }
    const int previewAccessSmoke = arguments.indexOf("--preview-access-smoke");
    if (previewAccessSmoke >= 0 && previewAccessSmoke + 1 < arguments.size()) {
        // This entry runs only a synthetic stream, before any real device UI
        // is constructed, and refuses to touch the observer's normal settings.
        if (isolatedSettingsDirectory.isEmpty()) return 29;
        using namespace planetcapture::ui;
        const QString directory = QFileInfo(arguments.at(previewAccessSmoke + 1)).absoluteFilePath();
        QDir().mkpath(directory);
        PreviewStreamPanel panel;
        panel.findChild<QCheckBox*>("previewStreamPublicAccess")->setChecked(true);
        panel.findChild<QLineEdit*>("previewStreamPublicHost")->setText("127.0.0.1");
        const QString password = QStringLiteral("Isolated-TLS-preview-test-only-2026");
        panel.setFrameProvider([](const PreviewExportOptions&) {
            QImage image(64, 48, QImage::Format_RGB32); image.fill(Qt::green); return image;
        });
        bool finished = false;
        const auto finish = [&application, &directory, &finished](bool okay) {
            if (finished) return;
            finished = true;
            QSaveFile file(directory + "/preview-access.json");
            const bool opened = file.open(QIODevice::WriteOnly);
            const QJsonObject report{{"result", okay ? "passed" : "failed"},
                {"httpsCertificateVerified", okay}, {"anonymousStreamRejected", okay},
                {"loginAndMjpeg", okay}, {"tlsBackend", QSslSocket::activeBackend()}};
            const bool saved = opened && file.write(QJsonDocument(report).toJson()) >= 0 && file.commit();
            application.exit(okay && saved ? 0 : 29);
        };
        bool initialized = panel.setAccessPassword(password) && panel.start();
        if (!initialized) {
            QTimer::singleShot(0, &application, [finish] { finish(false); });
            return application.exec();
        }
        QSslSocket client;
        auto ssl = QSslConfiguration::defaultConfiguration();
        ssl.addCaCertificate(QSslCertificate(QSettings{}.value("previewStream/tls/certificate").toByteArray(), QSsl::Der));
        client.setSslConfiguration(ssl);
        int phase = 0; QByteArray received; QByteArray cookie;
        QObject::connect(&client, &QSslSocket::encrypted, &application, [&] {
            if (phase == 1) {
                const QByteArray body = "password=" + password.toUtf8();
                client.write("POST /login HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: " +
                    QByteArray::number(body.size()) + "\r\n\r\n" + body);
            } else client.write("GET /stream.mjpg HTTP/1.1\r\nHost: localhost\r\n" +
                    (phase == 2 ? "Cookie: " + cookie + "\r\n" : QByteArray{}) + "\r\n");
        });
        QObject::connect(&client, &QSslSocket::readyRead, &application, [&] {
            received += client.readAll();
            if (phase == 2 && received.contains(QByteArray::fromHex("ffd9")))
                finish(received.startsWith("HTTP/1.1 200") && received.contains("multipart/x-mixed-replace"));
        });
        QObject::connect(&client, &QSslSocket::disconnected, &application, [&] {
            if (phase == 0 && received.startsWith("HTTP/1.1 401")) phase = 1;
            else if (phase == 1 && received.startsWith("HTTP/1.1 303")) {
                const auto index = received.indexOf("Set-Cookie: ");
                if (index < 0) { finish(false); return; }
                const auto start = index + 12;
                cookie = received.mid(start, received.indexOf(';', start) - start);
                phase = 2;
            } else { finish(false); return; }
            received.clear();
            QTimer::singleShot(0, &client, [&] { client.connectToHostEncrypted("127.0.0.1", panel.port()); });
        });
        QTimer::singleShot(15000, &application, [finish] { finish(false); });
        QTimer::singleShot(0, &client, [&] { client.connectToHostEncrypted("127.0.0.1", panel.port()); });
        return application.exec();
    }
    const auto phd2ReadOnlyIndex = arguments.indexOf("--phd2-readonly");
    if (phd2ReadOnlyIndex >= 0 && phd2ReadOnlyIndex + 1 < arguments.size()) {
        const auto outputPath =
            QFileInfo(arguments.at(phd2ReadOnlyIndex + 1)).absoluteFilePath();
        planetcapture::ui::AscomDeviceSession session(
            QStringLiteral("PHD2"), QStringLiteral("Guider"),
            QStringLiteral("Guider"), 1);
        session.selectBackend(QStringLiteral("phd2"), {});
        QString connectError;
        const bool connected = session.setConnected(true, &connectError);
        QVariant state;
        QVariant stateCode;
        QVariant settle;
        QVariant lastEvent;
        QString stateError;
        QString stateCodeError;
        QString settleError;
        QString lastEventError;
        const bool stateRead = connected && session.read(
            QStringLiteral("PHD2State"), &state, &stateError);
        const bool stateCodeRead = connected && session.read(
            QStringLiteral("PHD2StateCode"), &stateCode, &stateCodeError);
        const bool settleRead = connected && session.read(
            QStringLiteral("PHD2SettleSummary"), &settle, &settleError);
        const bool lastEventRead = connected && session.read(
            QStringLiteral("PHD2LastEvent"), &lastEvent, &lastEventError);
        QString disconnectError;
        const bool disconnected = !connected || session.setConnected(false, &disconnectError);
        const bool valid = connected && stateRead && stateCodeRead && settleRead &&
                           lastEventRead && !stateCode.toString().isEmpty() && disconnected;
        const QJsonObject report{
            {QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("mode"), QStringLiteral("phd2-read-only")},
            {QStringLiteral("connected"), connected},
            {QStringLiteral("stateRead"), stateRead},
            {QStringLiteral("state"), state.toString()},
            {QStringLiteral("stateCodeRead"), stateCodeRead},
            {QStringLiteral("stateCode"), stateCode.toString()},
            {QStringLiteral("settleRead"), settleRead},
            {QStringLiteral("settleSummary"), settle.toString()},
            {QStringLiteral("lastEventRead"), lastEventRead},
            {QStringLiteral("lastEvent"), lastEvent.toString()},
            {QStringLiteral("disconnected"), disconnected},
            {QStringLiteral("result"), valid ? QStringLiteral("passed")
                                              : QStringLiteral("failed")},
            {QStringLiteral("connectError"), connectError},
            {QStringLiteral("stateError"), stateError},
            {QStringLiteral("stateCodeError"), stateCodeError},
            {QStringLiteral("settleError"), settleError},
            {QStringLiteral("lastEventError"), lastEventError},
            {QStringLiteral("disconnectError"), disconnectError},
        };
        QSaveFile output(outputPath);
        bool saved = output.open(QIODevice::WriteOnly);
        if (saved) {
            saved = output.write(QJsonDocument(report).toJson(QJsonDocument::Indented)) >= 0 &&
                    output.commit();
        }
        planetcapture::Logger::instance().write(
            valid && saved ? planetcapture::LogLevel::Info
                           : planetcapture::LogLevel::Error,
            "phd2.readonly",
            QStringLiteral("connect=%1 state=%2 last_event=%3 disconnect=%4 saved=%5")
                .arg(connected)
                .arg(stateCode.toString(), lastEvent.toString())
                .arg(disconnected)
                .arg(saved)
                .toStdString());
        planetcapture::Logger::instance().write(
            planetcapture::LogLevel::Info, "application", "PlanetCapture stopped");
        return valid && saved ? 0 : 21;
    }
    const auto focuserMotionIndex = arguments.indexOf("--ascom-focuser-motion");
    if (focuserMotionIndex >= 0 && focuserMotionIndex + 3 < arguments.size()) {
        const auto progId = arguments.at(focuserMotionIndex + 1);
        const auto outputPath =
            QFileInfo(arguments.at(focuserMotionIndex + 2)).absoluteFilePath();
        const bool confirmed =
            arguments.at(focuserMotionIndex + 3) == QStringLiteral("CONFIRM-FOCUSER-MOTION");
        QString discoveryWarning;
        const auto drivers = planetcapture::ui::AscomDeviceClient::registeredDrivers(
            QStringLiteral("Focuser"), &discoveryWarning);
        bool selectedRegistered = false;
        for (const auto& driver : drivers) {
            selectedRegistered = selectedRegistered ||
                                 driver.progId.compare(progId, Qt::CaseInsensitive) == 0;
        }

        planetcapture::ui::AscomDeviceClient client(progId);
        QString connectError;
        const bool connected = confirmed && selectedRegistered &&
                               client.setConnected(true, &connectError);
        QVariant absoluteValue;
        QVariant originalValue;
        QVariant maxStepValue;
        QVariant initiallyMovingValue;
        QString absoluteError;
        QString originalError;
        QString maxStepError;
        QString initiallyMovingError;
        const bool absoluteRead = connected && client.readProperty(
            QStringLiteral("Absolute"), &absoluteValue, &absoluteError);
        const bool originalRead = connected && client.readProperty(
            QStringLiteral("Position"), &originalValue, &originalError);
        const bool maxStepRead = connected && client.readProperty(
            QStringLiteral("MaxStep"), &maxStepValue, &maxStepError);
        const bool initiallyMovingRead = connected && client.readProperty(
            QStringLiteral("IsMoving"), &initiallyMovingValue, &initiallyMovingError);
        const int originalPosition = originalValue.toInt();
        const int maxStep = maxStepValue.toInt();
        int targetPosition = originalPosition;
        if (originalPosition + 10 <= maxStep) {
            targetPosition = originalPosition + 10;
        } else if (originalPosition >= 10) {
            targetPosition = originalPosition - 10;
        }
        const bool preconditions = absoluteRead && absoluteValue.toBool() &&
                                   originalRead && maxStepRead && maxStep > 0 &&
                                   initiallyMovingRead && !initiallyMovingValue.toBool() &&
                                   targetPosition != originalPosition;

        auto waitForPosition = [&](int expected, int timeoutMs, QString* error) {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < timeoutMs) {
                QVariant movingValue;
                QVariant positionValue;
                QString movingError;
                QString positionError;
                const bool movingRead = client.readProperty(
                    QStringLiteral("IsMoving"), &movingValue, &movingError);
                const bool positionRead = client.readProperty(
                    QStringLiteral("Position"), &positionValue, &positionError);
                if (!movingRead || !positionRead) {
                    if (error) *error = !movingRead ? movingError : positionError;
                    return false;
                }
                if (!movingValue.toBool() && positionValue.toInt() == expected) return true;
                QThread::msleep(100);
            }
            if (error) {
                *error = QStringLiteral("等待调焦器到达位置 %1 超时").arg(expected);
            }
            return false;
        };

        QString moveError;
        QString targetWaitError;
        QString restoreError;
        QString restoreWaitError;
        QString haltError;
        bool moveIssued = false;
        bool targetReached = false;
        bool restoreIssued = false;
        bool restored = false;
        if (preconditions) {
            moveIssued = client.invokeMethod(QStringLiteral("Move"), {targetPosition},
                                             nullptr, &moveError);
            if (moveIssued) {
                targetReached = waitForPosition(targetPosition, 15000, &targetWaitError);
            }
            // Once a motion was attempted, always request the original position again.
            restoreIssued = client.invokeMethod(QStringLiteral("Move"), {originalPosition},
                                                nullptr, &restoreError);
            if (restoreIssued) {
                restored = waitForPosition(originalPosition, 20000, &restoreWaitError);
            }
            if (!restored) {
                client.invokeMethod(QStringLiteral("Halt"), {}, nullptr, &haltError);
            }
        }

        QVariant finalPositionValue;
        QVariant finalMovingValue;
        QString finalPositionError;
        QString finalMovingError;
        const bool finalPositionRead = connected && client.readProperty(
            QStringLiteral("Position"), &finalPositionValue, &finalPositionError);
        const bool finalMovingRead = connected && client.readProperty(
            QStringLiteral("IsMoving"), &finalMovingValue, &finalMovingError);
        QString disconnectError;
        const bool disconnected = !connected || client.setConnected(false, &disconnectError);
        const bool valid = confirmed && selectedRegistered && connected && preconditions &&
                           moveIssued && targetReached && restoreIssued && restored &&
                           finalPositionRead && finalPositionValue.toInt() == originalPosition &&
                           finalMovingRead && !finalMovingValue.toBool() && disconnected;
        const QJsonObject report{
            {QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("mode"), QStringLiteral("guarded-focuser-motion")},
            {QStringLiteral("progId"), progId},
            {QStringLiteral("confirmed"), confirmed},
            {QStringLiteral("registeredDriverCount"), drivers.size()},
            {QStringLiteral("selectedRegistered"), selectedRegistered},
            {QStringLiteral("connected"), connected},
            {QStringLiteral("absoluteRead"), absoluteRead},
            {QStringLiteral("absolute"), absoluteValue.toBool()},
            {QStringLiteral("originalPositionRead"), originalRead},
            {QStringLiteral("originalPosition"), originalPosition},
            {QStringLiteral("maxStepRead"), maxStepRead},
            {QStringLiteral("maxStep"), maxStep},
            {QStringLiteral("initiallyMovingRead"), initiallyMovingRead},
            {QStringLiteral("initiallyMoving"), initiallyMovingValue.toBool()},
            {QStringLiteral("preconditionsPassed"), preconditions},
            {QStringLiteral("targetPosition"), targetPosition},
            {QStringLiteral("moveIssued"), moveIssued},
            {QStringLiteral("targetReached"), targetReached},
            {QStringLiteral("restoreIssued"), restoreIssued},
            {QStringLiteral("restored"), restored},
            {QStringLiteral("finalPositionRead"), finalPositionRead},
            {QStringLiteral("finalPosition"), finalPositionValue.toInt()},
            {QStringLiteral("finalMovingRead"), finalMovingRead},
            {QStringLiteral("finalMoving"), finalMovingValue.toBool()},
            {QStringLiteral("disconnected"), disconnected},
            {QStringLiteral("result"), valid ? QStringLiteral("passed")
                                              : QStringLiteral("failed")},
            {QStringLiteral("discoveryWarning"), discoveryWarning},
            {QStringLiteral("connectError"), connectError},
            {QStringLiteral("absoluteError"), absoluteError},
            {QStringLiteral("originalPositionError"), originalError},
            {QStringLiteral("maxStepError"), maxStepError},
            {QStringLiteral("initiallyMovingError"), initiallyMovingError},
            {QStringLiteral("moveError"), moveError},
            {QStringLiteral("targetWaitError"), targetWaitError},
            {QStringLiteral("restoreError"), restoreError},
            {QStringLiteral("restoreWaitError"), restoreWaitError},
            {QStringLiteral("haltError"), haltError},
            {QStringLiteral("finalPositionError"), finalPositionError},
            {QStringLiteral("finalMovingError"), finalMovingError},
            {QStringLiteral("disconnectError"), disconnectError},
        };
        QSaveFile output(outputPath);
        bool saved = output.open(QIODevice::WriteOnly);
        if (saved) {
            saved = output.write(QJsonDocument(report).toJson(QJsonDocument::Indented)) >= 0 &&
                    output.commit();
        }
        planetcapture::Logger::instance().write(
            valid && saved ? planetcapture::LogLevel::Info
                           : planetcapture::LogLevel::Error,
            "ascom.focuser_motion",
            QStringLiteral("prog_id=%1 original=%2 target=%3 target_reached=%4 restored=%5 disconnect=%6 saved=%7")
                .arg(progId)
                .arg(originalPosition)
                .arg(targetPosition)
                .arg(targetReached)
                .arg(restored)
                .arg(disconnected)
                .arg(saved)
                .toStdString());
        planetcapture::Logger::instance().write(
            planetcapture::LogLevel::Info, "application", "PlanetCapture stopped");
        return valid && saved ? 0 : 20;
    }
    const auto ascomReadOnlyIndex = arguments.indexOf("--ascom-readonly");
    if (ascomReadOnlyIndex >= 0 && ascomReadOnlyIndex + 3 < arguments.size()) {
        const auto deviceType = arguments.at(ascomReadOnlyIndex + 1);
        const auto progId = arguments.at(ascomReadOnlyIndex + 2);
        const auto outputPath =
            QFileInfo(arguments.at(ascomReadOnlyIndex + 3)).absoluteFilePath();
        QString discoveryWarning;
        const auto drivers = planetcapture::ui::AscomDeviceClient::registeredDrivers(
            deviceType, &discoveryWarning);
        bool selectedRegistered = false;
        for (const auto& driver : drivers) {
            selectedRegistered = selectedRegistered ||
                                 driver.progId.compare(progId, Qt::CaseInsensitive) == 0;
        }

        QStringList deviceMembers;
        if (deviceType.compare(QStringLiteral("FilterWheel"), Qt::CaseInsensitive) == 0) {
            deviceMembers = {QStringLiteral("Names"), QStringLiteral("Position")};
        } else if (deviceType.compare(QStringLiteral("Focuser"), Qt::CaseInsensitive) == 0) {
            deviceMembers = {QStringLiteral("Absolute"), QStringLiteral("Position"),
                             QStringLiteral("IsMoving"), QStringLiteral("MaxStep"),
                             QStringLiteral("Temperature"), QStringLiteral("TempComp")};
        } else if (deviceType.compare(QStringLiteral("Rotator"), Qt::CaseInsensitive) == 0) {
            deviceMembers = {QStringLiteral("Position"), QStringLiteral("TargetPosition"),
                             QStringLiteral("IsMoving"), QStringLiteral("Reverse")};
        } else if (deviceType.compare(QStringLiteral("Telescope"), Qt::CaseInsensitive) == 0) {
            deviceMembers = {QStringLiteral("RightAscension"), QStringLiteral("Declination"),
                             QStringLiteral("Altitude"), QStringLiteral("Azimuth"),
                             QStringLiteral("Slewing"), QStringLiteral("AtPark"),
                             QStringLiteral("Tracking"), QStringLiteral("TrackingRate"),
                             QStringLiteral("IsPulseGuiding"),
                             QStringLiteral("GuideRateRightAscension"),
                             QStringLiteral("GuideRateDeclination")};
        } else if (deviceType.compare(QStringLiteral("Switch"), Qt::CaseInsensitive) == 0) {
            deviceMembers = {QStringLiteral("MaxSwitch")};
        } else if (deviceType.compare(QStringLiteral("CoverCalibrator"),
                                      Qt::CaseInsensitive) == 0) {
            deviceMembers = {QStringLiteral("CoverState"),
                             QStringLiteral("CalibratorState"),
                             QStringLiteral("Brightness"),
                             QStringLiteral("MaxBrightness")};
        } else if (deviceType.compare(QStringLiteral("ObservingConditions"),
                                      Qt::CaseInsensitive) == 0) {
            deviceMembers = {QStringLiteral("Temperature"), QStringLiteral("Humidity"),
                             QStringLiteral("Pressure"), QStringLiteral("DewPoint"),
                             QStringLiteral("WindSpeed"), QStringLiteral("CloudCover")};
        } else if (deviceType.compare(QStringLiteral("Dome"), Qt::CaseInsensitive) == 0) {
            deviceMembers = {QStringLiteral("Azimuth"), QStringLiteral("ShutterStatus"),
                             QStringLiteral("Slewing"), QStringLiteral("AtHome"),
                             QStringLiteral("AtPark")};
        } else if (deviceType.compare(QStringLiteral("SafetyMonitor"),
                                      Qt::CaseInsensitive) == 0) {
            deviceMembers = {QStringLiteral("IsSafe")};
        }

        planetcapture::ui::AscomDeviceClient client(progId);
        QString connectError;
        const bool connected = selectedRegistered && client.setConnected(true, &connectError);
        const QStringList commonMembers{QStringLiteral("Name"),
                                        QStringLiteral("Description"),
                                        QStringLiteral("DriverInfo"),
                                        QStringLiteral("DriverVersion"),
                                        QStringLiteral("InterfaceVersion")};
        QJsonArray reads;
        QJsonArray methodReads;
        int commonReadCount = 0;
        int deviceReadCount = 0;
        int methodReadCount = 0;
        auto appendRead = [&](const QString& member, bool common) {
            QVariant value;
            QString error;
            const bool success = connected && client.readProperty(member, &value, &error);
            if (success) {
                if (common) {
                    ++commonReadCount;
                } else {
                    ++deviceReadCount;
                }
            }
            reads.append(QJsonObject{
                {QStringLiteral("member"), member},
                {QStringLiteral("success"), success},
                {QStringLiteral("value"), QJsonValue::fromVariant(value)},
                {QStringLiteral("error"), error},
            });
        };
        for (const auto& member : commonMembers) appendRead(member, true);
        for (const auto& member : deviceMembers) appendRead(member, false);
        const bool switchDevice =
            deviceType.compare(QStringLiteral("Switch"), Qt::CaseInsensitive) == 0;
        if (connected && switchDevice) {
            QVariant countValue;
            QString countError;
            const bool countRead =
                client.readProperty(QStringLiteral("MaxSwitch"), &countValue, &countError);
            const int count = countRead ? std::clamp(countValue.toInt(), 0, 256) : 0;
            const QStringList methods{QStringLiteral("GetSwitchName"),
                                      QStringLiteral("GetSwitchDescription"),
                                      QStringLiteral("CanWrite"),
                                      QStringLiteral("MinSwitchValue"),
                                      QStringLiteral("MaxSwitchValue"),
                                      QStringLiteral("SwitchStep"),
                                      QStringLiteral("GetSwitchValue"),
                                      QStringLiteral("GetSwitch")};
            for (int index = 0; index < count; ++index) {
                for (const auto& method : methods) {
                    QVariant value;
                    QString error;
                    const bool success =
                        client.invokeMethod(method, {index}, &value, &error);
                    if (success) ++methodReadCount;
                    methodReads.append(QJsonObject{
                        {QStringLiteral("channel"), index},
                        {QStringLiteral("method"), method},
                        {QStringLiteral("success"), success},
                        {QStringLiteral("value"), QJsonValue::fromVariant(value)},
                        {QStringLiteral("error"), error},
                    });
                }
            }
        }

        QString disconnectError;
        const bool disconnected = connected && client.setConnected(false, &disconnectError);
        const bool valid = selectedRegistered && connected && disconnected &&
                           commonReadCount > 0 && deviceReadCount > 0 &&
                           (!switchDevice || methodReadCount > 0);
        const QJsonObject report{
            {QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("mode"), QStringLiteral("read-only")},
            {QStringLiteral("deviceType"), deviceType},
            {QStringLiteral("progId"), progId},
            {QStringLiteral("registeredDriverCount"), drivers.size()},
            {QStringLiteral("selectedRegistered"), selectedRegistered},
            {QStringLiteral("connected"), connected},
            {QStringLiteral("commonReadCount"), commonReadCount},
            {QStringLiteral("deviceReadCount"), deviceReadCount},
            {QStringLiteral("reads"), reads},
            {QStringLiteral("methodReadCount"), methodReadCount},
            {QStringLiteral("methodReads"), methodReads},
            {QStringLiteral("disconnected"), disconnected},
            {QStringLiteral("discoveryWarning"), discoveryWarning},
            {QStringLiteral("connectError"), connectError},
            {QStringLiteral("disconnectError"), disconnectError},
            {QStringLiteral("result"), valid ? QStringLiteral("passed")
                                               : QStringLiteral("failed")},
        };
        QSaveFile output(outputPath);
        bool saved = output.open(QIODevice::WriteOnly);
        if (saved) {
            saved = output.write(QJsonDocument(report).toJson(QJsonDocument::Indented)) >= 0 &&
                    output.commit();
        }
        planetcapture::Logger::instance().write(
            valid && saved ? planetcapture::LogLevel::Info
                           : planetcapture::LogLevel::Error,
            "ascom.readonly",
            QStringLiteral("type=%1 prog_id=%2 registered=%3 connect=%4 common_reads=%5 device_reads=%6 method_reads=%7 disconnect=%8 saved=%9")
                .arg(deviceType, progId)
                .arg(selectedRegistered)
                .arg(connected)
                .arg(commonReadCount)
                .arg(deviceReadCount)
                .arg(methodReadCount)
                .arg(disconnected)
                .arg(saved)
                .toStdString());
        planetcapture::Logger::instance().write(
            planetcapture::LogLevel::Info, "application", "PlanetCapture stopped");
        return valid && saved ? 0 : 19;
    }
    const auto ascomSmokeIndex = arguments.indexOf("--ascom-smoke");
    if (ascomSmokeIndex >= 0 && ascomSmokeIndex + 3 < arguments.size()) {
        const auto deviceType = arguments.at(ascomSmokeIndex + 1);
        const auto progId = arguments.at(ascomSmokeIndex + 2);
        const auto outputPath =
            QFileInfo(arguments.at(ascomSmokeIndex + 3)).absoluteFilePath();
        QString discoveryWarning;
        const auto drivers = planetcapture::ui::AscomDeviceClient::registeredDrivers(
            deviceType, &discoveryWarning);
        QJsonArray registeredDrivers;
        bool selectedRegistered = false;
        for (const auto& driver : drivers) {
            registeredDrivers.append(QJsonObject{
                {QStringLiteral("name"), driver.name},
                {QStringLiteral("progId"), driver.progId},
            });
            selectedRegistered = selectedRegistered ||
                                 driver.progId.compare(progId, Qt::CaseInsensitive) == 0;
        }
        planetcapture::ui::AscomDeviceClient client(progId);
        QString connectError;
        const bool connected = selectedRegistered && client.setConnected(true, &connectError);
        QVariant namesValue;
        QVariant positionValue;
        QString propertyError;
        const bool namesRead = connected &&
                               client.readProperty(QStringLiteral("Names"),
                                                   &namesValue, &propertyError);
        const bool positionRead = connected &&
                                  client.readProperty(QStringLiteral("Position"),
                                                      &positionValue, &propertyError);
        int filterNameCount = namesValue.toStringList().size();
        if (filterNameCount == 0) filterNameCount = namesValue.toList().size();
        const bool positionWritten = positionRead && positionValue.toInt() >= 0 &&
                                     client.writeProperty(QStringLiteral("Position"),
                                                          positionValue.toInt(),
                                                          &propertyError);
        QString disconnectError;
        const bool disconnected = connected && client.setConnected(false, &disconnectError);
        const bool filterWheelRoundTrip =
            deviceType.compare(QStringLiteral("FilterWheel"), Qt::CaseInsensitive) != 0 ||
            (namesRead && filterNameCount > 0 && positionRead && positionWritten);
        const bool valid = selectedRegistered && connected && disconnected &&
                           filterWheelRoundTrip;
        const QJsonObject report{
            {QStringLiteral("deviceType"), deviceType},
            {QStringLiteral("progId"), progId},
            {QStringLiteral("registeredDriverCount"), drivers.size()},
            {QStringLiteral("registeredDrivers"), registeredDrivers},
            {QStringLiteral("selectedRegistered"), selectedRegistered},
            {QStringLiteral("connected"), connected},
            {QStringLiteral("namesRead"), namesRead},
            {QStringLiteral("filterNameCount"), filterNameCount},
            {QStringLiteral("positionRead"), positionRead},
            {QStringLiteral("position"), positionValue.toInt()},
            {QStringLiteral("positionWritten"), positionWritten},
            {QStringLiteral("propertyError"), propertyError},
            {QStringLiteral("disconnected"), disconnected},
            {QStringLiteral("discoveryWarning"), discoveryWarning},
            {QStringLiteral("connectError"), connectError},
            {QStringLiteral("disconnectError"), disconnectError},
            {QStringLiteral("result"), valid ? QStringLiteral("passed")
                                               : QStringLiteral("failed")},
        };
        QSaveFile output(outputPath);
        bool saved = output.open(QIODevice::WriteOnly);
        if (saved) {
            saved = output.write(QJsonDocument(report).toJson(QJsonDocument::Indented)) >= 0 &&
                    output.commit();
        }
        planetcapture::Logger::instance().write(
            valid && saved ? planetcapture::LogLevel::Info
                           : planetcapture::LogLevel::Error,
            "ascom.smoke",
            QStringLiteral("type=%1 prog_id=%2 registered=%3 connect=%4 properties=%5 disconnect=%6 saved=%7")
                .arg(deviceType, progId)
                .arg(selectedRegistered)
                .arg(connected)
                .arg(filterWheelRoundTrip)
                .arg(disconnected)
                .arg(saved)
                .toStdString());
        planetcapture::Logger::instance().write(
            planetcapture::LogLevel::Info, "application", "PlanetCapture stopped");
        return valid && saved ? 0 : 18;
    }
    if (arguments.contains("--reset-layout")) {
        QSettings settings;
        settings.remove(QStringLiteral("workspace"));
        planetcapture::Logger::instance().write(
            planetcapture::LogLevel::Info, "ui", "saved workspace layout reset");
    }

    auto window = std::make_unique<planetcapture::ui::MainWindow>();
    auto* windowPointer = window.get();
    if (qEnvironmentVariableIntValue("PLANETCAPTURE_HEADLESS") != 0) {
        window->setAttribute(Qt::WA_DontShowOnScreen, true);
    }
    window->show();
    const auto launcherPortIndex = arguments.indexOf("--automation-port");
    if (launcherPortIndex >= 0 && launcherPortIndex + 1 < arguments.size()) {
        bool validPort = false;
        const int port = arguments.at(launcherPortIndex + 1).toInt(&validPort);
        if (validPort && port > 0 && port <= 65535 &&
            !qEnvironmentVariableIsEmpty("PLANETCAPTURE_AUTOMATION_TOKEN")) {
            window->startLauncherAutomation(static_cast<quint16>(port));
        }
    }
    planetcapture::Logger::instance().write(
        planetcapture::LogLevel::Debug, "application", "top-level window shown");

    const bool demoMode = arguments.contains("--demo");
    const bool wantsLifecycleSmoke = arguments.contains("--lifecycle-smoke");
    const auto screenshotIndex = arguments.indexOf("--screenshot");
    const bool wantsScreenshot =
        screenshotIndex >= 0 && screenshotIndex + 1 < arguments.size();
    const auto recordingSmokeIndex = arguments.indexOf("--record-smoke");
    const bool wantsRecordingSmoke =
        recordingSmokeIndex >= 0 && recordingSmokeIndex + 1 < arguments.size();
    const auto autorunSmokeIndex = arguments.indexOf("--autorun-smoke");
    const auto channelWorkflowIndex=arguments.indexOf("--channel-workflow-smoke");
    const auto tuningSmokeIndex = arguments.indexOf("--tuning-smoke");
    if (tuningSmokeIndex >= 0 && tuningSmokeIndex + 1 < arguments.size()) {
        const auto output = QFileInfo(arguments.at(tuningSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(500, windowPointer, [windowPointer, output] { windowPointer->runTuningSmokeTest(output); });
    }
    if(channelWorkflowIndex>=0&&channelWorkflowIndex+1<arguments.size()){
        const auto output=QFileInfo(arguments.at(channelWorkflowIndex+1)).absoluteFilePath();
        QTimer::singleShot(500,windowPointer,[windowPointer,output]{windowPointer->runChannelWorkflowSmokeTest(output);});
    }
    const bool wantsAutorunSmoke =
        autorunSmokeIndex >= 0 && autorunSmokeIndex + 1 < arguments.size();
    const auto remoteSmokeIndex = arguments.indexOf("--remote-smoke");
    const bool wantsRemoteSmoke =
        remoteSmokeIndex >= 0 && remoteSmokeIndex + 1 < arguments.size();
    const auto frameLimitSmokeIndex = arguments.indexOf("--frame-limit-smoke");
    const bool wantsFrameLimitSmoke =
        frameLimitSmokeIndex >= 0 && frameLimitSmokeIndex + 1 < arguments.size();
    const auto timeLimitSmokeIndex = arguments.indexOf("--time-limit-smoke");
    const bool wantsTimeLimitSmoke =
        timeLimitSmokeIndex >= 0 && timeLimitSmokeIndex + 1 < arguments.size();
    const auto diagnosticsSmokeIndex = arguments.indexOf("--diagnostics-smoke");
    const bool wantsDiagnosticsSmoke =
        diagnosticsSmokeIndex >= 0 && diagnosticsSmokeIndex + 1 < arguments.size();
    const auto multiCameraSmokeIndex = arguments.indexOf("--multicamera-smoke");
    const bool wantsMultiCameraSmoke =
        multiCameraSmokeIndex >= 0 && multiCameraSmokeIndex + 1 < arguments.size();
    const auto formatsSmokeIndex = arguments.indexOf("--formats-smoke");
    const bool wantsFormatsSmoke =
        formatsSmokeIndex >= 0 && formatsSmokeIndex + 1 < arguments.size();
    const auto preRecordSmokeIndex = arguments.indexOf("--prerecord-smoke");
    const bool wantsPreRecordSmoke =
        preRecordSmokeIndex >= 0 && preRecordSmokeIndex + 1 < arguments.size();
    const auto qualityGateSmokeIndex = arguments.indexOf("--quality-gate-smoke");
    const bool wantsQualityGateSmoke =
        qualityGateSmokeIndex >= 0 && qualityGateSmokeIndex + 1 < arguments.size();
    const bool wantsGuidingSmoke = arguments.contains("--guiding-smoke");
    const bool wantsAutoExposureSmoke = arguments.contains("--autoexposure-smoke");
    const auto seeingTriggerSmokeIndex = arguments.indexOf("--seeing-smoke");
    const bool wantsSeeingTriggerSmoke =
        seeingTriggerSmokeIndex >= 0 && seeingTriggerSmokeIndex + 1 < arguments.size();
    const auto fieldToolsSmokeIndex = arguments.indexOf("--field-tools-smoke");
    const bool wantsFieldToolsSmoke =
        fieldToolsSmokeIndex >= 0 && fieldToolsSmokeIndex + 1 < arguments.size();
    const auto scientificToolsSmokeIndex = arguments.indexOf("--scientific-tools-smoke");
    const bool wantsScientificToolsSmoke =
        scientificToolsSmokeIndex >= 0 &&
        scientificToolsSmokeIndex + 1 < arguments.size();
    const auto advancedFieldSmokeIndex = arguments.indexOf("--advanced-field-smoke");
    const bool wantsAdvancedFieldSmoke =
        advancedFieldSmokeIndex >= 0 &&
        advancedFieldSmokeIndex + 1 < arguments.size();
    const auto workspaceSmokeIndex = arguments.indexOf("--workspace-smoke");
    const auto mosaicMotionSmokeIndex = arguments.indexOf("--mosaic-motion-smoke");
    if (mosaicMotionSmokeIndex >= 0 && mosaicMotionSmokeIndex + 1 < arguments.size()) {
        const auto output = QFileInfo(arguments.at(mosaicMotionSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(500, windowPointer, [windowPointer, output] { windowPointer->runMosaicMountMotionSmokeTest(output); });
    }
    const auto equipmentSmokeIndex = arguments.indexOf("--equipment-configuration-smoke");
    if (equipmentSmokeIndex >= 0 && equipmentSmokeIndex + 1 < arguments.size()) {
        const auto output = QFileInfo(arguments.at(equipmentSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(500, windowPointer, [windowPointer, output] {
            windowPointer->runEquipmentConfigurationSmokeTest(output);
        });
    }
    const bool wantsWorkspaceSmoke =
        workspaceSmokeIndex >= 0 && workspaceSmokeIndex + 1 < arguments.size();
    const auto solarSmokeIndex = arguments.indexOf("--solar-smoke");
    const bool wantsSolarSmoke =
        solarSmokeIndex >= 0 && solarSmokeIndex + 1 < arguments.size();
    const auto lunarReferenceSmokeIndex =
        arguments.indexOf("--lunar-reference-online-smoke");
    const bool wantsLunarReferenceSmoke = lunarReferenceSmokeIndex >= 0 &&
        lunarReferenceSmokeIndex + 1 < arguments.size();
    const auto lunarSurfaceSmokeIndex = arguments.indexOf("--lunar-surface-smoke");
    const bool wantsLunarSurfaceSmoke = lunarSurfaceSmokeIndex >= 0 &&
        lunarSurfaceSmokeIndex + 3 < arguments.size();
    if (wantsLunarSurfaceSmoke) {
        const auto input = arguments.at(lunarSurfaceSmokeIndex + 1);
        const auto reference = arguments.at(lunarSurfaceSmokeIndex + 2);
        const auto output = arguments.at(lunarSurfaceSmokeIndex + 3);
        QTimer::singleShot(100, windowPointer, [windowPointer, input, reference, output] {
            windowPointer->runLunarSurfaceSmokeTest(input, reference, output);
        });
    }
    const auto sequenceScriptSmokeIndex = arguments.indexOf("--script-smoke");
    const bool wantsSequenceScriptSmoke =
        sequenceScriptSmokeIndex >= 0 && sequenceScriptSmokeIndex + 1 < arguments.size();
    const auto connectionMemorySmokeIndex =
        arguments.indexOf("--connection-memory-smoke");
    const bool wantsConnectionMemorySmoke = connectionMemorySmokeIndex >= 0 &&
        connectionMemorySmokeIndex + 1 < arguments.size();
    const auto settingsPersistenceSmokeIndex =
        arguments.indexOf("--settings-persistence-smoke");
    const bool wantsSettingsPersistenceSmoke = settingsPersistenceSmokeIndex >= 0 &&
        settingsPersistenceSmokeIndex + 1 < arguments.size();

    if (demoMode || wantsScreenshot) {
        QTimer::singleShot(100, windowPointer, [windowPointer] { windowPointer->startDemo(); });
    }
    if (wantsLifecycleSmoke) {
        planetcapture::Logger::instance().write(
            planetcapture::LogLevel::Debug, "application", "lifecycle smoke scheduled");
        QTimer::singleShot(300, &application, [&application] { application.exit(0); });
    }
    if (wantsConnectionMemorySmoke) {
        const QString outputPath = QFileInfo(
            arguments.at(connectionMemorySmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputPath] {
            windowPointer->runConnectionMemorySmokeTest(outputPath);
        });
    }
    if (wantsSettingsPersistenceSmoke) {
        const QString outputPath = QFileInfo(
            arguments.at(settingsPersistenceSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputPath] {
            windowPointer->runSettingsPersistenceSmokeTest(outputPath);
        });
    }
    if (wantsScreenshot) {
        const QString outputPath = QFileInfo(arguments.at(screenshotIndex + 1)).absoluteFilePath();
        QTimer::singleShot(900, windowPointer, [&application, windowPointer, outputPath] {
            const bool saved = windowPointer->grab().save(outputPath);
            application.exit(saved ? 0 : 2);
        });
    }
    if (wantsRecordingSmoke) {
        const QString outputPath =
            QFileInfo(arguments.at(recordingSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputPath] {
            qInfo() << "Starting recording smoke" << outputPath;
            windowPointer->runRecordingSmokeTest(outputPath);
        });
    }
    if (wantsFrameLimitSmoke) {
        const QString outputPath =
            QFileInfo(arguments.at(frameLimitSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputPath] {
            windowPointer->runFrameLimitSmokeTest(outputPath);
        });
    }
    if (wantsTimeLimitSmoke) {
        const QString outputPath =
            QFileInfo(arguments.at(timeLimitSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputPath] {
            windowPointer->runTimeLimitSmokeTest(outputPath);
        });
    }
    if (wantsAutorunSmoke) {
        const QString outputDirectory =
            QFileInfo(arguments.at(autorunSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputDirectory] {
            windowPointer->runAutorunSmokeTest(outputDirectory);
        });
    }
    if (wantsRemoteSmoke) {
        bool validPort = false;
        const auto port = arguments.at(remoteSmokeIndex + 1).toUShort(&validPort);
        if (validPort) {
            QTimer::singleShot(100, windowPointer, [windowPointer, port] {
                windowPointer->runRemoteSmokeTest(port);
            });
        } else {
            QTimer::singleShot(0, &application, [&application] { application.exit(8); });
        }
    }
    if (wantsDiagnosticsSmoke) {
        const QString outputPath =
            QFileInfo(arguments.at(diagnosticsSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputPath] {
            windowPointer->runDiagnosticsSmokeTest(outputPath);
        });
    }
    if (wantsMultiCameraSmoke) {
        const QString outputPath =
            QFileInfo(arguments.at(multiCameraSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputPath] {
            windowPointer->runMultiCameraSmokeTest(outputPath);
        });
    }
    if (wantsFormatsSmoke) {
        const QString outputDirectory =
            QFileInfo(arguments.at(formatsSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputDirectory] {
            windowPointer->runCaptureFormatsSmokeTest(outputDirectory);
        });
    }
    if (wantsPreRecordSmoke) {
        const QString outputPath =
            QFileInfo(arguments.at(preRecordSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputPath] {
            windowPointer->runPreRecordSmokeTest(outputPath);
        });
    }
    if (wantsQualityGateSmoke) {
        const QString outputPath =
            QFileInfo(arguments.at(qualityGateSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputPath] {
            windowPointer->runQualityGateSmokeTest(outputPath);
        });
    }
    if (wantsGuidingSmoke) {
        QTimer::singleShot(100, windowPointer, [windowPointer] {
            windowPointer->runGuidingSmokeTest();
        });
    }
    if (wantsAutoExposureSmoke) {
        QTimer::singleShot(100, windowPointer, [windowPointer] {
            windowPointer->runAutoExposureSmokeTest();
        });
    }
    if (wantsSeeingTriggerSmoke) {
        const QString outputDirectory =
            QFileInfo(arguments.at(seeingTriggerSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputDirectory] {
            windowPointer->runSeeingTriggerSmokeTest(outputDirectory);
        });
    }
    if (wantsFieldToolsSmoke) {
        const QString outputDirectory =
            QFileInfo(arguments.at(fieldToolsSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputDirectory] {
            windowPointer->runFieldToolsSmokeTest(outputDirectory);
        });
    }
    if (wantsScientificToolsSmoke) {
        const QString outputDirectory =
            QFileInfo(arguments.at(scientificToolsSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputDirectory] {
            windowPointer->runScientificToolsSmokeTest(outputDirectory);
        });
    }
    if (wantsAdvancedFieldSmoke) {
        const QString outputDirectory =
            QFileInfo(arguments.at(advancedFieldSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputDirectory] {
            windowPointer->runAdvancedFieldSuiteSmokeTest(outputDirectory);
        });
    }
    if (wantsWorkspaceSmoke) {
        const QString outputPath =
            QFileInfo(arguments.at(workspaceSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputPath] {
            windowPointer->runWorkspaceSmokeTest(outputPath);
        });
    }
    if (wantsSolarSmoke) {
        const QString outputDirectory =
            QFileInfo(arguments.at(solarSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputDirectory] {
            windowPointer->runSolarObservingSmokeTest(outputDirectory);
        });
    }
    if (wantsLunarReferenceSmoke) {
        const QString outputDirectory = QFileInfo(
            arguments.at(lunarReferenceSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer,
            [windowPointer, outputDirectory] {
                windowPointer->runLunarReferenceOnlineSmokeTest(outputDirectory);
            });
    }
    if (wantsSequenceScriptSmoke) {
        const QString outputDirectory =
            QFileInfo(arguments.at(sequenceScriptSmokeIndex + 1)).absoluteFilePath();
        QTimer::singleShot(100, windowPointer, [windowPointer, outputDirectory] {
            windowPointer->runSequenceScriptSmokeTest(outputDirectory);
        });
    }

    const int exitCode = application.exec();
    window.reset();
    planetcapture::Logger::instance().write(
        planetcapture::LogLevel::Info, "application", "PlanetCapture stopped");
    return exitCode;
}
