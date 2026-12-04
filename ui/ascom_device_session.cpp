#include "ascom_device_session.hpp"
#include "bounded_axis_motion.hpp"

#include "planetcapture/core/logging.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <format>
#include <future>

namespace planetcapture::ui {
namespace {

std::mutex capabilityCacheFileMutex;

QString capabilityCachePath()
{
    const auto directory = QStandardPaths::writableLocation(
        QStandardPaths::AppLocalDataLocation);
    QDir{}.mkpath(directory);
    return directory + QStringLiteral("/ascom-capabilities.json");
}

void setError(QString* target, const QString& value)
{
    if (target) {
        *target = value;
    }
}

QString unsupported(const QString& member)
{
    return QObject::tr("当前设备不支持 %1").arg(member);
}

bool isUnsupportedFailure(const QString& error)
{
    const auto folded = error.toCaseFolded();
    return folded.contains(QStringLiteral("not implemented")) ||
           folded.contains(QStringLiteral("not support")) ||
           folded.contains(QStringLiteral("member not found")) ||
           folded.contains(QStringLiteral("不支持"));
}

bool completionMatches(const QVariant& actual,
                       const DeviceCompletionCondition& condition)
{
    if (condition.member.isEmpty()) return true;
    bool actualNumberOk = false;
    bool expectedNumberOk = false;
    const double actualNumber = actual.toDouble(&actualNumberOk);
    const double expectedNumber = condition.expected.toDouble(&expectedNumberOk);
    if (actualNumberOk && expectedNumberOk) {
        return std::abs(actualNumber - expectedNumber) <= condition.tolerance;
    }
    return actual.toString().compare(condition.expected.toString(),
                                     Qt::CaseInsensitive) == 0;
}

} // namespace

AscomDeviceSession::AscomDeviceSession(QString title, QString ascomDeviceType,
                                       QString operationType, int instanceIndex, quint16 phd2Port)
    : title_(std::move(title)), ascomDeviceType_(std::move(ascomDeviceType)),
      operationType_(std::move(operationType)), instanceIndex_(instanceIndex), phd2Port_(phd2Port)
{
    workerThread_ = std::jthread(
        [this](std::stop_token stopToken) { workerLoop(stopToken); });
    initializeSimulator();
}

AscomDeviceSession::~AscomDeviceSession()
{
    if (boundedAxisCancel_) boundedAxisCancel_->store(true);
    if (connected_) {
        QString ignored;
        setConnected(false, &ignored);
    }
    workerThread_.request_stop();
    workerCondition_.notify_all();
    if (workerThread_.joinable()) workerThread_.join();
}

void AscomDeviceSession::selectBackend(const QString& kind, const QString& progId)
{
    if (connected_) {
        QString ignored;
        setConnected(false, &ignored);
    }
    backendKind_ = kind;
    progId_ = progId;
    connected_ = false;
    ++revision_;
    {
        std::scoped_lock lock(capabilityMutex_);
        unsupportedMembers_.clear();
        pollingFailureCounts_.clear();
        pollingRetryAfterUtcMs_.clear();
        capabilityLastRecordedUtcMs_.clear();
    }
    loadCapabilityCache();
    if (phd2_) {
        phd2_->abort();
        phd2_.reset();
    }
    phd2ReadBuffer_.clear();
    phd2Responses_.clear();
    phd2State_.reset();
    initializeSimulator();
}

bool AscomDeviceSession::showSetupDialog(QString* error)
{
    if (backendKind_ != QStringLiteral("ascom") || progId_.isEmpty()) {
        setError(error, QObject::tr("未选择 ASCOM 驱动"));
        return false;
    }
    const auto response = executeAscom(
        progId_, [](AscomDeviceClient& client) {
            WorkerResult result;
            result.success = client.showSetupDialog(&result.error);
            return result;
        });
    const bool success = response.success;
    setError(error, response.error);
    logOperation("setup", QStringLiteral("SetupDialog"), success,
                 error ? *error : QString{});
    return success;
}

bool AscomDeviceSession::setConnected(bool connected, QString* error)
{
    if (!connected && boundedAxisCancel_) boundedAxisCancel_->store(true);
    if (backendKind_ == QStringLiteral("simulator") ||
        backendKind_ == QStringLiteral("internal-centroid") ||
        backendKind_ == QStringLiteral("internal-feature")) {
        connected_ = connected;
        ++revision_;
        logOperation("connection", QStringLiteral("Connected"), true);
        return true;
    }
    if (backendKind_ == QStringLiteral("phd2")) {
        if (!connected) {
            if (phd2_) phd2_->disconnectFromHost();
            phd2_.reset();
            phd2ReadBuffer_.clear();
            phd2Responses_.clear();
            phd2State_.reset();
            connected_ = false;
            ++revision_;
            logOperation("connection", QStringLiteral("Connected"), true);
            return true;
        }
        phd2_ = std::make_unique<QTcpSocket>();
        phd2_->connectToHost(QHostAddress::LocalHost, phd2Port_);
        if (!phd2_->waitForConnected(750)) {
            setError(error, QObject::tr("未检测到 PHD2（127.0.0.1:4400）。请先启动 PHD2 并启用服务器。"));
            phd2_.reset();
            logOperation("connection", QStringLiteral("Connected"), false,
                         error ? *error : QString{});
            return false;
        }
        phd2ReadBuffer_.clear();
        phd2Responses_.clear();
        phd2State_.reset();
        connected_ = true;
        QJsonValue appState;
        QString protocolError;
        if (!sendPhd2Request(QStringLiteral("get_app_state"), {}, &appState,
                             &protocolError)) {
            phd2_->abort();
            phd2_.reset();
            connected_ = false;
            setError(error, QObject::tr("PHD2 协议握手失败：%1").arg(protocolError));
            logOperation("connection", QStringLiteral("Connected"), false,
                         error ? *error : QString{});
            return false;
        }
        phd2State_.setAppState(appState.toString());
        ++revision_;
        logOperation("connection", QStringLiteral("Connected"), true);
        return true;
    }
    if (backendKind_ != QStringLiteral("ascom") || progId_.isEmpty()) {
        setError(error, QObject::tr("未选择可连接的设备"));
        return false;
    }
    const auto response = executeAscom(
        progId_, [connected](AscomDeviceClient& client) {
            WorkerResult result;
            result.success = client.setConnected(connected, &result.error);
            return result;
        });
    const bool success = response.success;
    setError(error, response.error);
    if (success) {
        connected_ = connected;
        ++revision_;
    }
    logOperation("connection", QStringLiteral("Connected"), success,
                 error ? *error : QString{});
    return success;
}

void AscomDeviceSession::setConnectedAsync(
    bool requestedConnected, QObject* context,
    std::function<void(bool, const QString&)> completion)
{
    if (!requestedConnected && boundedAxisCancel_) boundedAxisCancel_->store(true);
    const QPointer<QObject> guardedContext(context);
    const auto finish = [this, guardedContext, requestedConnected, completion](
                            bool success, const QString& error) {
        workerBusy_.store(false);
        if (!guardedContext) return;
        QMetaObject::invokeMethod(
            guardedContext,
            [this, requestedConnected, completion, success, error] {
                if (success) {
                    connected_ = requestedConnected;
                    ++revision_;
                } else if (requestedConnected) {
                    connected_ = false;
                }
                logOperation("connection-async", QStringLiteral("Connected"),
                             success, error);
                completion(success, error);
            },
            Qt::QueuedConnection);
    };

    if (workerBusy_.exchange(true)) {
        if (guardedContext) {
            const auto error = QObject::tr("设备正在执行上一条命令，请稍候");
            QMetaObject::invokeMethod(
                guardedContext,
                [completion, error] {
                    completion(false, error);
                },
                Qt::QueuedConnection);
        }
        return;
    }

    if (backendKind_ == QStringLiteral("simulator") ||
        backendKind_.startsWith(QStringLiteral("internal-"))) {
        finish(true, {});
        return;
    }

    if (backendKind_ == QStringLiteral("phd2")) {
        ++connectionRequestId_;
        const auto requestId = connectionRequestId_;
        if (!requestedConnected) {
            if (phd2_) phd2_->abort();
            phd2_.reset();
            phd2ReadBuffer_.clear();
            phd2Responses_.clear();
            phd2State_.reset();
            finish(true, {});
            return;
        }

        if (phd2_) phd2_->abort();
        phd2_ = std::make_unique<QTcpSocket>();
        auto* socket = phd2_.get();
        QObject::connect(socket, &QTcpSocket::connected, guardedContext,
            [this, guardedContext, requestId, finish]() mutable {
                if (requestId != connectionRequestId_ || !phd2_) return;
                phd2ReadBuffer_.clear();
                phd2Responses_.clear();
                phd2State_.reset();
                phd2State_.setAppState(QStringLiteral("Connected"));
                finish(true, {});
            });
        QObject::connect(socket, &QTcpSocket::errorOccurred, guardedContext,
            [this, requestId, finish](QAbstractSocket::SocketError) mutable {
                if (requestId != connectionRequestId_ || !workerBusy_.load()) return;
                const auto error = QObject::tr("无法连接 PHD2 127.0.0.1:4400：%1")
                                       .arg(phd2_ ? phd2_->errorString()
                                                  : QObject::tr("连接已取消"));
                ++connectionRequestId_;
                if (phd2_) phd2_->abort();
                phd2_.reset();
                finish(false, error);
            });
        QTimer::singleShot(1500, guardedContext,
            [this, requestId, finish]() mutable {
                if (requestId != connectionRequestId_ || !workerBusy_.load()) return;
                ++connectionRequestId_;
                if (phd2_) phd2_->abort();
                phd2_.reset();
                finish(false, QObject::tr("连接 PHD2 超时（127.0.0.1:4400）"));
            });
        socket->connectToHost(QHostAddress::LocalHost, phd2Port_);
        return;
    }

    if (backendKind_ != QStringLiteral("ascom") || progId_.isEmpty()) {
        finish(false, QObject::tr("未选择可连接的设备"));
        return;
    }

    const auto selectedProgId = progId_;
    enqueueWorker([this, selectedProgId, requestedConnected,
                   finish = std::move(finish)]() mutable {
        QString error;
        bool success = false;
        try {
            if (!workerAscom_ || workerProgId_ != selectedProgId) {
                workerAscom_.reset();
                workerAscom_ = std::make_unique<AscomDeviceClient>(selectedProgId);
                workerProgId_ = selectedProgId;
            }
            success = workerAscom_->setConnected(requestedConnected, &error);
        } catch (const std::exception& caught) {
            error = QString::fromUtf8(caught.what());
        }
        finish(success, error);
    });
}

bool AscomDeviceSession::connected() const noexcept { return connected_; }

bool AscomDeviceSession::read(const QString& member, QVariant* value, QString* error)
{
    if (!connected_) {
        setError(error, QObject::tr("设备尚未连接"));
        return false;
    }
    if (backendKind_ == QStringLiteral("phd2")) {
        QString pumpError;
        if (!processPhd2Messages(0, &pumpError)) {
            setError(error, pumpError);
            return false;
        }
        if (member == QStringLiteral("PHD2State")) {
            if (value) *value = phd2StateText();
            return true;
        }
        if (member == QStringLiteral("PHD2StateCode")) {
            if (value) *value = phd2State_.appState();
            return true;
        }
        if (member == QStringLiteral("PHD2SettleStatus")) {
            QString status = QStringLiteral("idle");
            switch (phd2State_.settlePhase()) {
            case Phd2ProtocolState::SettlePhase::Pending:
                status = QStringLiteral("pending");
                break;
            case Phd2ProtocolState::SettlePhase::Succeeded:
                status = QStringLiteral("succeeded");
                break;
            case Phd2ProtocolState::SettlePhase::Failed:
                status = QStringLiteral("failed");
                break;
            case Phd2ProtocolState::SettlePhase::Idle:
                break;
            }
            if (value) *value = status;
            return true;
        }
        if (member == QStringLiteral("PHD2SettleSummary")) {
            if (value) *value = phd2SettleText();
            return true;
        }
        if (member == QStringLiteral("PHD2SettleError")) {
            if (value) *value = phd2State_.lastError();
            return true;
        }
        if (member == QStringLiteral("PHD2LastEvent")) {
            if (value) *value = phd2State_.lastEvent();
            return true;
        }
        if (member == QStringLiteral("IsPulseGuiding")) {
            const auto state = phd2State_.appState();
            if (value) {
                *value = state == QStringLiteral("Guiding") ||
                         state == QStringLiteral("LostLock") ||
                         phd2State_.settlePhase() ==
                             Phd2ProtocolState::SettlePhase::Pending;
            }
            return true;
        }
        setError(error, unsupported(member));
        return false;
    }
    if (backendKind_.startsWith(QStringLiteral("internal-"))) {
        if (member == QStringLiteral("PHD2State")) {
            if (value) {
                *value = backendKind_ == QStringLiteral("internal-centroid")
                             ? QObject::tr("内置目标质心")
                             : QObject::tr("内置局部特征点");
            }
            return true;
        }
        return simulatorRead(member, value, error);
    }
    const auto operationKey = QStringLiteral("read");
    if (isKnownUnsupported(operationKey, member)) {
        setError(error, unsupported(member));
        return false;
    }
    bool success = false;
    QElapsedTimer operationTimer;
    operationTimer.start();
    if (backendKind_ == QStringLiteral("simulator")) {
        success = simulatorRead(member, value, error);
    } else {
        const auto response = executeAscom(
            progId_, [&member](AscomDeviceClient& client) {
                WorkerResult result;
                result.success = client.readProperty(member, &result.value, &result.error);
                return result;
            });
        success = response.success;
        if (value) *value = response.value;
        setError(error, response.error);
        if (!success) rememberUnsupported(operationKey, member, response.error);
    }
    if (backendKind_ == QStringLiteral("ascom")) {
        recordCapability(operationKey, member, success, operationTimer.elapsed(),
                         error ? *error : QString{});
    }
    if (!success) {
        logOperation("read", member, false, error ? *error : QString{});
    }
    return success;
}

bool AscomDeviceSession::write(const QString& member, const QVariant& value,
                               QString* error)
{
    if (!connected_) {
        setError(error, QObject::tr("设备尚未连接"));
        return false;
    }
    const auto operationKey = QStringLiteral("write");
    if (isKnownUnsupported(operationKey, member)) {
        setError(error, unsupported(member));
        return false;
    }
    bool success = false;
    QElapsedTimer operationTimer;
    operationTimer.start();
    if (backendKind_ == QStringLiteral("simulator") ||
        backendKind_.startsWith(QStringLiteral("internal-"))) {
        success = simulatorWrite(member, value, error);
    } else if (backendKind_ == QStringLiteral("phd2")) {
        setError(error, unsupported(member));
    } else {
        const auto response = executeAscom(
            progId_, [&member, &value](AscomDeviceClient& client) {
                WorkerResult result;
                result.success = client.writeProperty(member, value, &result.error);
                return result;
            });
        success = response.success;
        setError(error, response.error);
        if (!success) rememberUnsupported(operationKey, member, response.error);
    }
    if (backendKind_ == QStringLiteral("ascom")) {
        recordCapability(operationKey, member, success, operationTimer.elapsed(),
                         error ? *error : QString{});
    }
    if (success) {
        ++revision_;
    }
    logOperation("write", member, success, error ? *error : QString{});
    return success;
}

void AscomDeviceSession::readAsync(
    const QString& member, QObject* context,
    std::function<void(bool, const QVariant&, const QString&)> completion)
{
    const QPointer<QObject> guardedContext(context);
    if (backendKind_ != QStringLiteral("ascom")) {
        QVariant value;
        QString error;
        const bool success = read(member, &value, &error);
        QMetaObject::invokeMethod(guardedContext,
            [completion = std::move(completion), success, value, error] {
                completion(success, value, error);
            }, Qt::QueuedConnection);
        return;
    }
    if (!connected_) {
        const auto error = QObject::tr("设备尚未连接");
        QMetaObject::invokeMethod(guardedContext,
            [completion = std::move(completion), error] {
                completion(false, {}, error);
            }, Qt::QueuedConnection);
        return;
    }
    const auto selectedProgId = progId_;
    enqueueWorker([this, selectedProgId, member, guardedContext,
                   completion = std::move(completion)]() mutable {
        if (!workerAscom_ || workerProgId_ != selectedProgId) {
            workerAscom_.reset();
            workerAscom_ = std::make_unique<AscomDeviceClient>(selectedProgId);
            workerProgId_ = selectedProgId;
        }
        QVariant value;
        QString error;
        QElapsedTimer timer;
        timer.start();
        const bool success = workerAscom_->readProperty(member, &value, &error);
        recordCapability(QStringLiteral("read"), member, success, timer.elapsed(), error);
        if (!guardedContext) return;
        QMetaObject::invokeMethod(guardedContext,
            [completion = std::move(completion), success, value, error] {
                completion(success, value, error);
            }, Qt::QueuedConnection);
    });
}

void AscomDeviceSession::queryAsync(
    const QVector<DeviceQuery>& queries, QObject* context,
    std::function<void(const DeviceQuerySnapshot&)> completion)
{
    const QPointer<QObject> guardedContext(context);
    if (backendKind_ != QStringLiteral("ascom")) {
        DeviceQuerySnapshot snapshot;
        for (const auto& query : queries) {
            QVariant value;
            QString error;
            const bool success = query.method
                ? invoke(query.member, query.arguments, &value, &error)
                : read(query.member, &value, &error);
            if (success) snapshot.values.insert(query.key, value);
            else snapshot.errors.insert(query.key, error);
        }
        QMetaObject::invokeMethod(guardedContext,
            [completion = std::move(completion), snapshot] { completion(snapshot); },
            Qt::QueuedConnection);
        return;
    }
    if (!connected_) {
        DeviceQuerySnapshot snapshot;
        for (const auto& query : queries)
            snapshot.errors.insert(query.key, QObject::tr("设备尚未连接"));
        QMetaObject::invokeMethod(guardedContext,
            [completion = std::move(completion), snapshot] { completion(snapshot); },
            Qt::QueuedConnection);
        return;
    }

    const auto selectedProgId = progId_;
    enqueueWorker([this, selectedProgId, queries, guardedContext,
                   completion = std::move(completion)]() mutable {
        DeviceQuerySnapshot snapshot;
        try {
            if (!workerAscom_ || workerProgId_ != selectedProgId) {
                workerAscom_.reset();
                workerAscom_ = std::make_unique<AscomDeviceClient>(selectedProgId);
                workerProgId_ = selectedProgId;
            }
            for (const auto& query : queries) {
                const auto operation = query.method ? QStringLiteral("invoke")
                                                    : QStringLiteral("read");
                if (isKnownUnsupported(operation, query.member)) {
                    snapshot.errors.insert(query.key, unsupported(query.member));
                    continue;
                }
                QString backoffReason;
                if (isPollingBackedOff(operation, query.member, &backoffReason)) {
                    snapshot.errors.insert(query.key, backoffReason);
                    continue;
                }
                QVariant value;
                QString error;
                QElapsedTimer timer;
                timer.start();
                const bool success = query.method
                    ? workerAscom_->invokeMethod(query.member, query.arguments, &value, &error)
                    : workerAscom_->readProperty(query.member, &value, &error);
                recordCapability(operation, query.member, success, timer.elapsed(), error);
                notePollingResult(operation, query.member, success, error);
                if (success) snapshot.values.insert(query.key, value);
                else {
                    snapshot.errors.insert(query.key, error);
                    rememberUnsupported(operation, query.member, error);
                    logOperation(query.method ? "invoke" : "read", query.member, false, error);
                }
            }
        } catch (const std::exception& caught) {
            for (const auto& query : queries) {
                if (!snapshot.values.contains(query.key) && !snapshot.errors.contains(query.key))
                    snapshot.errors.insert(query.key, QString::fromUtf8(caught.what()));
            }
        }
        if (!guardedContext) return;
        QMetaObject::invokeMethod(guardedContext,
            [completion = std::move(completion), snapshot] { completion(snapshot); },
            Qt::QueuedConnection);
    });
}

void AscomDeviceSession::queryMountAxisRatesAsync(
    QObject* context,
    std::function<void(const MountAxisRateSnapshot&)> completion)
{
    const QPointer<QObject> guardedContext(context);
    if (!connected_) {
        MountAxisRateSnapshot snapshot;
        snapshot.error = QObject::tr("设备尚未连接");
        QMetaObject::invokeMethod(
            guardedContext, [completion = std::move(completion), snapshot] {
                completion(snapshot);
            }, Qt::QueuedConnection);
        return;
    }
    if (backendKind_ != QStringLiteral("ascom")) {
        MountAxisRateSnapshot snapshot;
        if (backendKind_ == QStringLiteral("simulator")) {
            snapshot.canMovePrimary = true;
            snapshot.canMoveSecondary = true;
            snapshot.primary.push_back({0.0, 5.0});
            snapshot.secondary.push_back({0.0, 5.0});
        } else {
            snapshot.error = QObject::tr("当前驱动未提供轴速率查询");
        }
        QMetaObject::invokeMethod(
            guardedContext, [completion = std::move(completion), snapshot] {
                completion(snapshot);
            }, Qt::QueuedConnection);
        return;
    }

    const auto selectedProgId = progId_;
    enqueueWorker([this, selectedProgId, guardedContext,
                   completion = std::move(completion)]() mutable {
        MountAxisRateSnapshot snapshot;
        try {
            if (!workerAscom_ || workerProgId_ != selectedProgId) {
                workerAscom_.reset();
                workerAscom_ = std::make_unique<AscomDeviceClient>(selectedProgId);
                workerProgId_ = selectedProgId;
            }
            const auto readAxis = [this](AscomDeviceClient& client, int axis,
                                         bool& canMove,
                                         QVector<AscomAxisRate>& rates,
                                         QString& combinedError) {
                QVariant canMoveValue;
                QString capabilityError;
                canMove = client.invokeMethod(
                              QStringLiteral("CanMoveAxis"), {axis},
                              &canMoveValue, &capabilityError) &&
                          canMoveValue.toBool();
                if (!canMove) {
                    if (!capabilityError.isEmpty()) combinedError += capabilityError;
                    return;
                }
                QString ratesError;
                if (!client.readAxisRates(axis, &rates, &ratesError)) {
                    if (!combinedError.isEmpty()) combinedError += QStringLiteral("；");
                    combinedError += ratesError;
                }
            };
            readAxis(*workerAscom_, 0, snapshot.canMovePrimary,
                     snapshot.primary, snapshot.error);
            readAxis(*workerAscom_, 1, snapshot.canMoveSecondary,
                     snapshot.secondary, snapshot.error);
        } catch (const std::exception& caught) {
            snapshot.error = QString::fromUtf8(caught.what());
        }
        if (!guardedContext) return;
        QMetaObject::invokeMethod(
            guardedContext,
            [completion = std::move(completion), snapshot] {
                completion(snapshot);
            },
            Qt::QueuedConnection);
    });
}

void AscomDeviceSession::moveAxisForAsync(
    int axis, double rate, int milliseconds, QObject* context,
    std::function<void(bool, const QString&)> completion)
{
    const QPointer<QObject> guarded(context);
    const auto reject = [guarded, completion](const QString& error) {
        if (guarded) QMetaObject::invokeMethod(guarded, [completion, error] { completion(false, error); }, Qt::QueuedConnection);
    };
    if (!connected_ || busy() || (backendKind_ != "ascom" && backendKind_ != "simulator") ||
        axis < 0 || axis > 1 || !std::isfinite(rate) || std::abs(rate) < 1e-10 ||
        std::abs(rate) > .04 || milliseconds < 50 || milliseconds > 1000) {
        reject(QObject::tr("有界轴移动参数无效、设备未连接或正在执行其他命令")); return;
    }
    std::uint64_t actionId{};
    try {
        actionId = actionState_.begin("BoundedMoveAxis", std::chrono::milliseconds(10000));
        actionState_.markRunning(actionId);
    } catch (const std::exception& error) { reject(QString::fromUtf8(error.what())); return; }
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    boundedAxisCancel_ = cancelled;
    workerBusy_.store(true);
    const bool simulated = backendKind_ == "simulator";
    const auto progId = progId_;
    if (simulated) simulatorValues_["Slewing"] = true;
    enqueueWorker([this, guarded, completion = std::move(completion), axis, rate, milliseconds,
                   actionId, cancelled, simulated, progId] {
        QString error;
        bool interrupted = false;
        BoundedAxisMotionResult result;
        try {
            if (!simulated && (!workerAscom_ || workerProgId_ != progId)) {
                workerAscom_ = std::make_unique<AscomDeviceClient>(progId); workerProgId_ = progId;
            }
            result = runBoundedAxisMotion(rate, milliseconds, [&](double requestedRate) {
                if (simulated) return true;
                QString commandError;
                const bool okay = workerAscom_->invokeMethod("MoveAxis", {axis, requestedRate}, nullptr, &commandError);
                if (!okay) error += commandError + QStringLiteral("；");
                return okay;
            }, [&] {
                if (!simulated && processPendingInterrupt(*workerAscom_, actionId, &error)) interrupted = true;
                return cancelled->load() || interrupted;
            });
            if (!simulated && !result.stopped) {
                QString abortError;
                workerAscom_->invokeMethod("AbortSlew", {}, nullptr, &abortError);
                error += QObject::tr("轴停止命令失败，已发送 AbortSlew：%1").arg(abortError);
            }
            if (!simulated && result.stopped) {
                // Zero rate must be sent at the deadline; physical deceleration
                // is checked afterwards, without lengthening motor-on time.
                QElapsedTimer settling; settling.start(); bool stopped = false;
                while (settling.elapsed() < 2500) {
                    if (processPendingInterrupt(*workerAscom_, actionId, &error)) interrupted = true;
                    QVariant slewing;
                    if (!workerAscom_->readProperty("Slewing", &slewing, &error)) break;
                    if (!slewing.toBool()) { stopped = true; break; }
                    std::this_thread::sleep_for(std::chrono::milliseconds(30));
                }
                if (!stopped) {
                    result.stopped = false; QString abortError;
                    workerAscom_->invokeMethod("AbortSlew", {}, nullptr, &abortError);
                    error += QObject::tr("轴停止状态未确认，已发送 AbortSlew 并停止马赛克：%1").arg(abortError);
                }
                result.cancelled |= interrupted || cancelled->load();
            }
        } catch (const std::exception& caught) { error = QString::fromUtf8(caught.what()); }
        if (!result.exception.empty()) error += QString::fromStdString(result.exception);
        const bool okay = result.success() && error.isEmpty();
        if (result.cancelled || interrupted) {
            actionState_.cancel(actionId, "bounded axis move stopped");
            if (error.isEmpty()) error = QObject::tr("轴移动已停止");
        } else if (okay) actionState_.complete(actionId, "axis stopped on serial worker");
        else actionState_.fail(actionId, error.toStdString());
        if (!simulated && workerAscom_) processPendingInterrupt(*workerAscom_, actionId, nullptr);
        {
            std::scoped_lock lock(interruptMutex_); workerBusy_.store(false);
        }
        Logger::instance().write(okay ? LogLevel::Info : LogLevel::Warning, "mosaic.axis",
            QStringLiteral("axis=%1 rate=%2 duration_ms=%3 elapsed_ms=%4 started=%5 stopped=%6 cancelled=%7 error=%8")
                .arg(axis).arg(rate, 0, 'f', 8).arg(milliseconds).arg(result.elapsedMilliseconds)
                .arg(result.started).arg(result.stopped).arg(result.cancelled).arg(error).toStdString());
        if (!guarded) return;
        QMetaObject::invokeMethod(guarded, [this, guarded, completion, cancelled, simulated, axis, rate, result, okay, error] {
            if (boundedAxisCancel_ == cancelled) boundedAxisCancel_.reset();
            if (simulated) {
                simulatorValues_["Slewing"] = false;
                const double travel = result.started ? rate * std::min(result.elapsedMilliseconds, 1000) / 1000.0 : 0.0;
                if (axis == 0) simulatorValues_["RightAscension"] = std::fmod(simulatorValues_.value("RightAscension").toDouble() + travel / 15.0 + 24.0, 24.0);
                else simulatorValues_["Declination"] = std::clamp(simulatorValues_.value("Declination").toDouble() + travel, -90.0, 90.0);
            }
            ++revision_; completion(okay, error);
        }, Qt::QueuedConnection);
    });
}

bool AscomDeviceSession::invoke(const QString& member, const QVariantList& arguments,
                                QVariant* result, QString* error)
{
    if (!connected_) {
        setError(error, QObject::tr("设备尚未连接"));
        return false;
    }
    if (backendKind_ == QStringLiteral("phd2")) {
        const bool success = invokePhd2(member, arguments, result, error);
        if (success) ++revision_;
        logOperation("invoke", member, success, error ? *error : QString{});
        return success;
    }
    const auto operationKey = QStringLiteral("invoke");
    if (isKnownUnsupported(operationKey, member)) {
        setError(error, unsupported(member));
        return false;
    }
    bool success = false;
    QElapsedTimer operationTimer;
    operationTimer.start();
    if (backendKind_ == QStringLiteral("simulator") ||
        backendKind_.startsWith(QStringLiteral("internal-"))) {
        success = simulatorInvoke(member, arguments, result, error);
    } else {
        const auto response = executeAscom(
            progId_, [&member, &arguments](AscomDeviceClient& client) {
                WorkerResult result;
                result.success = client.invokeMethod(member, arguments, &result.value,
                                                     &result.error);
                return result;
            });
        success = response.success;
        if (result) *result = response.value;
        setError(error, response.error);
        if (!success) rememberUnsupported(operationKey, member, response.error);
    }
    if (backendKind_ == QStringLiteral("ascom")) {
        recordCapability(operationKey, member, success, operationTimer.elapsed(),
                         error ? *error : QString{});
    }
    const bool isPollingQuery = member.startsWith(QStringLiteral("Get")) ||
                                member == QStringLiteral("CanWrite");
    if (success && !isPollingQuery) {
        ++revision_;
    }
    // Switch drivers expose their live values through methods rather than properties.
    // Do not flood a remote test log with successful one-second polling calls; failures
    // and every state-changing command remain fully recorded.
    if (!success || !isPollingQuery) {
        logOperation("invoke", member, success, error ? *error : QString{});
    }
    return success;
}

void AscomDeviceSession::invokeAsync(
    const QString& member, const QVariantList& arguments, QObject* context,
    std::function<void(bool, const QString&)> completion,
    DeviceCompletionCondition condition, int timeoutMilliseconds)
{
    const QPointer<QObject> guardedContext(context);
    std::uint64_t actionId{};
    try {
        actionId = actionState_.begin(member.toStdString(),
            std::chrono::milliseconds(std::max(1, timeoutMilliseconds)));
        actionState_.markRunning(actionId);
    } catch (const std::exception& exception) {
        const auto error = QString::fromUtf8(exception.what());
        QMetaObject::invokeMethod(
            guardedContext,
            [completion = std::move(completion), error] { completion(false, error); },
            Qt::QueuedConnection);
        return;
    }
    if (backendKind_ == QStringLiteral("phd2")) {
        if (!connected_) {
            const auto error = QObject::tr("PHD2 服务器未连接");
            actionState_.fail(actionId, error.toStdString());
            QMetaObject::invokeMethod(guardedContext,
                [completion = std::move(completion), error] { completion(false, error); },
                Qt::QueuedConnection);
            return;
        }
        QString method;
        QJsonValue parameters;
        if (member == QStringLiteral("Guide")) {
            method = QStringLiteral("guide");
            parameters = QJsonObject{
                {QStringLiteral("settle"), QJsonObject{{QStringLiteral("pixels"), 1.5},
                    {QStringLiteral("time"), 8}, {QStringLiteral("timeout"), 40}}},
                {QStringLiteral("recalibrate"), false}};
        } else if (member == QStringLiteral("Dither")) {
            method = QStringLiteral("dither");
            parameters = QJsonObject{
                {QStringLiteral("amount"), arguments.isEmpty() ? 1.5 : arguments.first().toDouble()},
                {QStringLiteral("raOnly"), false},
                {QStringLiteral("settle"), QJsonObject{{QStringLiteral("pixels"), 1.5},
                    {QStringLiteral("time"), 8}, {QStringLiteral("timeout"), 40}}}};
        } else if (member == QStringLiteral("StopCapture")) {
            method = QStringLiteral("stop_capture");
        } else {
            const auto error = unsupported(member);
            actionState_.fail(actionId, error.toStdString());
            QMetaObject::invokeMethod(guardedContext,
                [completion = std::move(completion), error] { completion(false, error); },
                Qt::QueuedConnection);
            return;
        }
        const bool settling = member == QStringLiteral("Guide") ||
                              member == QStringLiteral("Dither");
        if (settling) phd2State_.beginSettleRequest();
        workerBusy_.store(true);
        enqueueWorker([this, method, parameters, member, settling, actionId,
                       guardedContext, completion = std::move(completion)]() mutable {
            QString error;
            bool success = false;
            QTcpSocket socket;
            socket.connectToHost(QHostAddress::LocalHost, phd2Port_);
            if (!socket.waitForConnected(750)) {
                error = QObject::tr("无法连接 PHD2 127.0.0.1:4400：%1")
                            .arg(socket.errorString());
            } else {
                constexpr qint64 requestId = 9'000'001;
                QJsonObject request{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                    {QStringLiteral("method"), method},
                                    {QStringLiteral("id"), requestId}};
                if (!parameters.isUndefined() && !parameters.isNull())
                    request.insert(QStringLiteral("params"), parameters);
                auto payload = QJsonDocument(request).toJson(QJsonDocument::Compact);
                payload.append('\n');
                if (socket.write(payload) != payload.size() || !socket.waitForBytesWritten(750)) {
                    error = QObject::tr("PHD2 命令发送失败：%1").arg(socket.errorString());
                } else {
                    QByteArray buffer;
                    QElapsedTimer timer;
                    timer.start();
                    while (timer.elapsed() < 2000 && !success && error.isEmpty()) {
                        if (!socket.waitForReadyRead(std::max(1, 2000 - static_cast<int>(timer.elapsed())))) {
                            if (socket.error() != QAbstractSocket::SocketTimeoutError)
                                error = socket.errorString();
                            break;
                        }
                        buffer.append(socket.readAll());
                        qsizetype newline{};
                        while ((newline = buffer.indexOf('\n')) >= 0) {
                            const auto line = buffer.left(newline).trimmed();
                            buffer.remove(0, newline + 1);
                            QJsonParseError parseError;
                            const auto document = QJsonDocument::fromJson(line, &parseError);
                            if (parseError.error != QJsonParseError::NoError || !document.isObject()) continue;
                            const auto response = document.object();
                            if (response.value(QStringLiteral("id")).toInteger() != requestId) continue;
                            if (response.contains(QStringLiteral("error")))
                                error = QJsonDocument(response.value(QStringLiteral("error")).toObject())
                                            .toJson(QJsonDocument::Compact);
                            else success = true;
                            break;
                        }
                    }
                    if (!success && error.isEmpty()) error = QObject::tr("PHD2 响应超时");
                }
            }
            if (success) actionState_.complete(actionId, "PHD2 command accepted");
            else actionState_.fail(actionId, error.toStdString());
            workerBusy_.store(false);
            if (!guardedContext) return;
            QMetaObject::invokeMethod(guardedContext,
                [this, member, settling, completion = std::move(completion), success, error] {
                    if (!success && settling) phd2State_.failSettleRequest(error);
                    if (success) ++revision_;
                    logOperation("invoke-async", member, success, error);
                    completion(success, error);
                }, Qt::QueuedConnection);
        });
        return;
    }
    if (backendKind_ != QStringLiteral("ascom")) {
        QString error;
        bool success = invoke(member, arguments, nullptr, &error);
        if (success && !condition.member.isEmpty()) {
            QVariant actual;
            success = read(condition.member, &actual, &error) &&
                      completionMatches(actual, condition);
            if (!success && error.isEmpty()) {
                error = QObject::tr("设备未达到完成条件：%1").arg(condition.member);
            }
        }
        if (success) actionState_.complete(actionId, "driver command completed");
        else actionState_.fail(actionId, error.toStdString());
        QMetaObject::invokeMethod(
            guardedContext,
            [completion = std::move(completion), success, error] {
                completion(success, error);
            },
            Qt::QueuedConnection);
        return;
    }
    if (!connected_) {
        const auto error = QObject::tr("设备尚未连接");
        actionState_.fail(actionId, error.toStdString());
        QMetaObject::invokeMethod(
            guardedContext,
            [completion = std::move(completion), error] {
                completion(false, error);
            },
            Qt::QueuedConnection);
        return;
    }

    workerBusy_.store(true);
    const auto selectedProgId = progId_;
    enqueueWorker(
        [this, selectedProgId, member, arguments, guardedContext, actionId,
         condition, timeoutMilliseconds,
         completion = std::move(completion)]() mutable {
            if (!workerAscom_ || workerProgId_ != selectedProgId) {
                workerAscom_.reset();
                workerAscom_ = std::make_unique<AscomDeviceClient>(selectedProgId);
                workerProgId_ = selectedProgId;
            }
            QString error;
            QElapsedTimer operationTimer;
            operationTimer.start();
            bool success = workerAscom_->invokeMethod(
                member, arguments, nullptr, &error);
            recordCapability(QStringLiteral("invoke"), member, success,
                             operationTimer.elapsed(), error);
            bool interrupted = false;
            if (success && processPendingInterrupt(*workerAscom_, actionId, &error)) {
                success = false;
                interrupted = true;
            }
            if (success && !condition.member.isEmpty()) {
                actionState_.markWaiting(actionId, condition.member.toStdString());
                const bool focuserMove = operationType_ == QStringLiteral("Focuser") &&
                    member == QStringLiteral("Move") &&
                    condition.member == QStringLiteral("Position");
                const auto deadline = std::chrono::steady_clock::now() +
                                      std::chrono::milliseconds(
                                          std::max(1, timeoutMilliseconds));
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                bool matched = false;
                int stablePolls = 0;
                while (std::chrono::steady_clock::now() < deadline) {
                    if (processPendingInterrupt(*workerAscom_, actionId, &error)) {
                        success = false;
                        interrupted = true;
                        break;
                    }
                    QVariant actual;
                    QElapsedTimer pollTimer;
                    pollTimer.start();
                    const bool readOk = workerAscom_->readProperty(
                        condition.member, &actual, &error);
                    recordCapability(QStringLiteral("read"), condition.member,
                                     readOk, pollTimer.elapsed(), error);
                    if (!readOk) { success = false; break; }
                    bool atTarget = completionMatches(actual, condition);
                    if (focuserMove) {
                        QVariant moving;
                        QElapsedTimer movingTimer;
                        movingTimer.start();
                        const bool movingReadOk = workerAscom_->readProperty(
                            QStringLiteral("IsMoving"), &moving, &error);
                        recordCapability(QStringLiteral("read"),
                                         QStringLiteral("IsMoving"), movingReadOk,
                                         movingTimer.elapsed(), error);
                        if (!movingReadOk) { success = false; break; }
                        atTarget = atTarget && !moving.toBool();
                    }
                    stablePolls = atTarget ? stablePolls + 1 : 0;
                    if (stablePolls >= (focuserMove ? 4 : 1) &&
                        (!focuserMove || operationTimer.elapsed() >= 800)) {
                        matched = true;
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(
                        focuserMove ? 150 : 100));
                }
                if (success && !matched) {
                    success = false;
                    error = QObject::tr("等待设备稳定超时：%1%2")
                                .arg(condition.member,
                                     focuserMove ? QStringLiteral(" / IsMoving") : QString{});
                }
            }
            if (success) actionState_.complete(actionId,
                condition.member.isEmpty() ? "driver command completed"
                                           : "physical completion condition satisfied");
            else if (!interrupted) {
                if (error.contains(QObject::tr("超时"))) actionState_.checkTimeout();
                actionState_.fail(actionId, error.toStdString());
            }
            // Close the small race where Stop is clicked after the final device poll
            // but before the busy flag is cleared. Such a late request is still sent.
            processPendingInterrupt(*workerAscom_, actionId, nullptr);
            {
                std::scoped_lock interruptLock(interruptMutex_);
                workerBusy_.store(false);
            }
            if (!guardedContext) return;
            QMetaObject::invokeMethod(
                guardedContext,
                [this, member, completion = std::move(completion), success, error] {
                    if (success) ++revision_;
                    logOperation("invoke-async", member, success, error);
                    completion(success, error);
                },
                Qt::QueuedConnection);
        });
}

void AscomDeviceSession::invokeEmergencyAsync(
    const QString& member, const QVariantList& arguments, QObject* context,
    std::function<void(bool, const QString&)> completion)
{
    const QPointer<QObject> guardedContext(context);
    auto finish = [guardedContext, completion = std::move(completion)](
                            bool success, const QString& error) mutable {
        if (!guardedContext) return;
        QMetaObject::invokeMethod(
            guardedContext,
            [completion = std::move(completion), success, error]() mutable {
                completion(success, error);
            },
            Qt::QueuedConnection);
    };
    const bool emergencyMember =
        member == QStringLiteral("AbortSlew") ||
        member == QStringLiteral("HaltCover") ||
        member == QStringLiteral("Halt") ||
        member == QStringLiteral("StopCapture");
    if (!emergencyMember) {
        finish(false, QObject::tr("%1 不是可抢占执行的停止命令").arg(member));
        return;
    }
    if (!connected_) {
        finish(false, QObject::tr("设备尚未连接"));
        return;
    }

    if (member == "AbortSlew" && boundedAxisCancel_) {
        boundedAxisCancel_->store(true);
        if (backendKind_ == "simulator") { finish(true, {}); return; }
    }

    if (backendKind_ != QStringLiteral("ascom") || !workerBusy_.load()) {
        invokeAsync(member, arguments, context, std::move(finish));
        return;
    }

    {
        std::scoped_lock lock(interruptMutex_);
        if (!workerBusy_.load()) {
            invokeAsync(member, arguments, context, std::move(finish));
            return;
        }
        if (!actionState_.active()) {
            finish(false, QObject::tr("当前命令不能被停止，请等待驱动返回"));
            return;
        }
        if (pendingInterrupt_) {
            finish(false, QObject::tr("停止命令已经发送，请稍候"));
            return;
        }
        pendingInterrupt_ = PendingInterrupt{
            member, arguments, guardedContext, std::move(finish)};
    }
    ++revision_;
}

bool AscomDeviceSession::processPendingInterrupt(
    AscomDeviceClient& client, std::uint64_t interruptedActionId,
    QString* actionError)
{
    std::optional<PendingInterrupt> pending;
    {
        std::scoped_lock lock(interruptMutex_);
        if (!pendingInterrupt_) return false;
        pending = std::move(pendingInterrupt_);
        pendingInterrupt_.reset();
    }

    QString error;
    QElapsedTimer timer;
    timer.start();
    const bool success = client.invokeMethod(
        pending->member, pending->arguments, nullptr, &error);
    recordCapability(QStringLiteral("invoke-emergency"), pending->member,
                     success, timer.elapsed(), error);
    logOperation("invoke-emergency", pending->member, success, error);
    if (success) {
        actionState_.cancel(interruptedActionId, "stopped by user");
        ++revision_;
        if (actionError) *actionError = QObject::tr("操作已由用户停止");
    }
    if (pending->context) {
        QMetaObject::invokeMethod(
            pending->context,
            [completion = std::move(pending->completion), success, error]() mutable {
                completion(success, error);
            },
            Qt::QueuedConnection);
    }
    return success;
}

void AscomDeviceSession::writeAsync(
    const QString& member, const QVariant& value, QObject* context,
    std::function<void(bool, const QString&)> completion,
    DeviceCompletionCondition condition, int timeoutMilliseconds)
{
    const QPointer<QObject> guardedContext(context);
    std::uint64_t actionId{};
    try {
        actionId = actionState_.begin(member.toStdString(),
            std::chrono::milliseconds(std::max(1, timeoutMilliseconds)));
        actionState_.markRunning(actionId);
    } catch (const std::exception& exception) {
        const auto error = QString::fromUtf8(exception.what());
        QMetaObject::invokeMethod(guardedContext,
            [completion = std::move(completion), error] { completion(false, error); },
            Qt::QueuedConnection);
        return;
    }
    if (backendKind_ != QStringLiteral("ascom")) {
        QString error;
        bool success = write(member, value, &error);
        if (success && !condition.member.isEmpty()) {
            QVariant actual;
            success = read(condition.member, &actual, &error) &&
                      completionMatches(actual, condition);
        }
        if (success) actionState_.complete(actionId, "driver property written");
        else actionState_.fail(actionId, error.toStdString());
        QMetaObject::invokeMethod(guardedContext,
            [completion = std::move(completion), success, error] {
                completion(success, error);
            }, Qt::QueuedConnection);
        return;
    }
    if (!connected_) {
        const auto error = QObject::tr("设备尚未连接");
        actionState_.fail(actionId, error.toStdString());
        QMetaObject::invokeMethod(guardedContext,
            [completion = std::move(completion), error] { completion(false, error); },
            Qt::QueuedConnection);
        return;
    }
    workerBusy_.store(true);
    const auto selectedProgId = progId_;
    enqueueWorker([this, selectedProgId, member, value, guardedContext, actionId,
                   condition, timeoutMilliseconds,
                   completion = std::move(completion)]() mutable {
        if (!workerAscom_ || workerProgId_ != selectedProgId) {
            workerAscom_.reset();
            workerAscom_ = std::make_unique<AscomDeviceClient>(selectedProgId);
            workerProgId_ = selectedProgId;
        }
        QString error;
        QElapsedTimer operationTimer;
        operationTimer.start();
        bool success = workerAscom_->writeProperty(member, value, &error);
        recordCapability(QStringLiteral("write"), member, success,
                         operationTimer.elapsed(), error);
        if (success && !condition.member.isEmpty()) {
            actionState_.markWaiting(actionId, condition.member.toStdString());
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::milliseconds(
                                      std::max(1, timeoutMilliseconds));
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            bool matched = false;
            while (std::chrono::steady_clock::now() < deadline) {
                QVariant actual;
                if (!workerAscom_->readProperty(condition.member, &actual, &error)) {
                    success = false;
                    break;
                }
                if (completionMatches(actual, condition)) { matched = true; break; }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (success && !matched) {
                success = false;
                error = QObject::tr("等待设备完成超时：%1").arg(condition.member);
            }
        }
        if (success) actionState_.complete(actionId,
            condition.member.isEmpty() ? "driver property written"
                                       : "physical completion condition satisfied");
        else actionState_.fail(actionId, error.toStdString());
        workerBusy_.store(false);
        if (!guardedContext) return;
        QMetaObject::invokeMethod(guardedContext,
            [this, member, completion = std::move(completion), success, error] {
                if (success) ++revision_;
                logOperation("write-async", member, success, error);
                completion(success, error);
            }, Qt::QueuedConnection);
    });
}

QString AscomDeviceSession::title() const { return title_; }
QString AscomDeviceSession::ascomDeviceType() const { return ascomDeviceType_; }
QString AscomDeviceSession::operationType() const { return operationType_; }
QString AscomDeviceSession::backendKind() const { return backendKind_; }
QString AscomDeviceSession::progId() const { return progId_; }
int AscomDeviceSession::instanceIndex() const noexcept { return instanceIndex_; }
quint64 AscomDeviceSession::revision() const noexcept { return revision_.load(); }
bool AscomDeviceSession::busy() const noexcept { return workerBusy_.load(); }
DeviceActionSnapshot AscomDeviceSession::actionSnapshot() const
{
    return actionState_.snapshot();
}

bool AscomDeviceSession::refreshActionTimeout()
{
    const bool timedOut = actionState_.checkTimeout();
    if (timedOut) ++revision_;
    return timedOut;
}

bool AscomDeviceSession::phd2Available(int timeoutMilliseconds)
{
    QTcpSocket probe;
    probe.connectToHost(QHostAddress::LocalHost, 4400);
    const bool connected = probe.waitForConnected(timeoutMilliseconds);
    probe.abort();
    return connected;
}

AscomDeviceSession::WorkerResult AscomDeviceSession::executeAscom(
    const QString& progId, const AscomOperation& operation)
{
    auto promise = std::make_shared<std::promise<WorkerResult>>();
    auto future = promise->get_future();
    enqueueWorker([this, progId, operation, promise] {
        WorkerResult result;
        try {
            if (!workerAscom_ || workerProgId_ != progId) {
                workerAscom_.reset();
                workerAscom_ = std::make_unique<AscomDeviceClient>(progId);
                workerProgId_ = progId;
            }
            result = operation(*workerAscom_);
        } catch (const std::exception& exception) {
            result.error = QString::fromUtf8(exception.what());
        }
        promise->set_value(std::move(result));
    });
    return future.get();
}

void AscomDeviceSession::enqueueWorker(std::function<void()> task)
{
    {
        std::scoped_lock lock(workerMutex_);
        workerQueue_.push_back(std::move(task));
    }
    workerCondition_.notify_one();
}

void AscomDeviceSession::workerLoop(std::stop_token stopToken)
{
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock lock(workerMutex_);
            workerCondition_.wait(lock, stopToken, [this] {
                return !workerQueue_.empty();
            });
            if (workerQueue_.empty()) {
                if (stopToken.stop_requested()) break;
                continue;
            }
            task = std::move(workerQueue_.front());
            workerQueue_.pop_front();
        }
        task();
    }
    workerAscom_.reset();
    workerProgId_.clear();
}

bool AscomDeviceSession::invokePhd2(const QString& member,
                                    const QVariantList& arguments,
                                    QVariant* result, QString* error)
{
    if (!phd2_ || phd2_->state() != QAbstractSocket::ConnectedState) {
        setError(error, QObject::tr("PHD2 服务器未连接"));
        return false;
    }
    QString method;
    QJsonValue parameters;
    if (member == QStringLiteral("Guide")) {
        method = QStringLiteral("guide");
        parameters = QJsonObject{
            {QStringLiteral("settle"),
             QJsonObject{{QStringLiteral("pixels"), 1.5},
                         {QStringLiteral("time"), 8},
                         {QStringLiteral("timeout"), 40}}},
            {QStringLiteral("recalibrate"), false}};
    } else if (member == QStringLiteral("StopCapture")) {
        method = QStringLiteral("stop_capture");
    } else if (member == QStringLiteral("Dither")) {
        method = QStringLiteral("dither");
        parameters = QJsonObject{
            {QStringLiteral("amount"),
             arguments.isEmpty() ? 1.5 : arguments.first().toDouble()},
            {QStringLiteral("raOnly"), false},
            {QStringLiteral("settle"),
             QJsonObject{{QStringLiteral("pixels"), 1.5},
                         {QStringLiteral("time"), 8},
                         {QStringLiteral("timeout"), 40}}}};
    } else {
        setError(error, unsupported(member));
        return false;
    }
    const bool settlingCommand = member == QStringLiteral("Guide") ||
                                 member == QStringLiteral("Dither");
    if (settlingCommand) phd2State_.beginSettleRequest();
    QJsonValue response;
    const bool success = sendPhd2Request(method, parameters, &response, error);
    if (!success && settlingCommand) {
        phd2State_.failSettleRequest(error ? *error : QObject::tr("PHD2 命令失败"));
    }
    if (success && member == QStringLiteral("StopCapture")) {
        phd2State_.setAppState(QStringLiteral("Stopped"));
    }
    if (result) *result = response.toVariant();
    return success;
}

const Phd2ProtocolState* AscomDeviceSession::pollPhd2State(QString* error)
{
    return processPhd2Messages(0, error) ? &phd2State_ : nullptr;
}

void AscomDeviceSession::requestPhd2Async(const QString& method, const QJsonValue& parameters,
                                         QObject* context, std::function<void(QJsonValue, QString)> completion)
{
    if (!phd2_ || phd2_->state() != QAbstractSocket::ConnectedState) {
        completion({}, QObject::tr("PHD2 连接已断开"));
        return;
    }
    const auto id = ++phd2RequestId_;
    QJsonObject request{{"method", method}, {"id", static_cast<qint64>(id)}};
    if (!parameters.isUndefined() && !parameters.isNull()) request["params"] = parameters;
    const auto line = QJsonDocument(request).toJson(QJsonDocument::Compact) + "\r\n";
    if (phd2_->write(line) != line.size()) {
        completion({}, phd2_->errorString());
        return;
    }
    auto* poll = new QTimer(context);
    const auto socket = QPointer<QTcpSocket>(phd2_.get());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    QObject::connect(poll, &QTimer::timeout, poll, [this, poll, socket, id, deadline, cb = std::move(completion)] {
        QString error;
        QJsonValue result;
        if (!socket || socket != phd2_.get()) error = QObject::tr("PHD2 会话已更换");
        else if (processPhd2Messages(0, &error)) {
            const auto found = phd2Responses_.find(id);
            if (found == phd2Responses_.end()) {
                if (std::chrono::steady_clock::now() < deadline) return;
                error = QObject::tr("PHD2 响应超时");
            } else {
                const auto response = found.value();
                phd2Responses_.erase(found);
                if (response.contains("result")) result = response.value("result");
                else error = response.value("error").toObject().value("message").toString(QObject::tr("PHD2 请求失败"));
            }
        }
        poll->stop();
        poll->deleteLater();
        cb(result, error);
    });
    poll->start(40);
}

bool AscomDeviceSession::sendPhd2Request(const QString& method,
                                         const QJsonValue& parameters,
                                         QJsonValue* result, QString* error,
                                         int timeoutMilliseconds)
{
    if (!phd2_ || phd2_->state() != QAbstractSocket::ConnectedState) {
        setError(error, QObject::tr("PHD2 服务器未连接"));
        return false;
    }
    const quint64 requestId = ++phd2RequestId_;
    QJsonObject request{{QStringLiteral("method"), method},
                        {QStringLiteral("id"), static_cast<double>(requestId)}};
    if (!parameters.isUndefined() && !parameters.isNull()) {
        request.insert(QStringLiteral("params"), parameters);
    }
    const auto bytes = QJsonDocument(request).toJson(QJsonDocument::Compact) + "\r\n";
    if (phd2_->write(bytes) != bytes.size() || !phd2_->waitForBytesWritten(500)) {
        setError(error, QObject::tr("向 PHD2 发送命令失败：%1").arg(phd2_->errorString()));
        return false;
    }

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMilliseconds) {
        const auto found = phd2Responses_.find(requestId);
        if (found != phd2Responses_.end()) {
            const auto response = found.value();
            phd2Responses_.erase(found);
            if (response.contains(QStringLiteral("error"))) {
                const auto responseError = response.value(QStringLiteral("error")).toObject();
                setError(error,
                         QObject::tr("PHD2 %1 失败（%2）：%3")
                             .arg(method)
                             .arg(responseError.value(QStringLiteral("code")).toInt())
                             .arg(responseError.value(QStringLiteral("message")).toString()));
                return false;
            }
            if (!response.contains(QStringLiteral("result"))) {
                setError(error, QObject::tr("PHD2 %1 返回缺少 result").arg(method));
                return false;
            }
            if (result) *result = response.value(QStringLiteral("result"));
            return true;
        }
        const int remaining = timeoutMilliseconds - static_cast<int>(timer.elapsed());
        if (!processPhd2Messages(std::min(250, remaining), error)) return false;
    }
    setError(error, QObject::tr("等待 PHD2 %1 响应超时").arg(method));
    return false;
}

bool AscomDeviceSession::processPhd2Messages(int waitMilliseconds, QString* error)
{
    if (!phd2_ || phd2_->state() != QAbstractSocket::ConnectedState) {
        setError(error, QObject::tr("PHD2 服务器未连接"));
        return false;
    }
    if (phd2_->bytesAvailable() == 0 && waitMilliseconds > 0 &&
        !phd2_->waitForReadyRead(waitMilliseconds)) {
        if (phd2_->state() != QAbstractSocket::ConnectedState) {
            setError(error, QObject::tr("PHD2 连接已断开：%1").arg(phd2_->errorString()));
            return false;
        }
        return true;
    }
    phd2ReadBuffer_.append(phd2_->readAll());
    for (;;) {
        const auto newline = phd2ReadBuffer_.indexOf('\n');
        if (newline < 0) break;
        const auto line = phd2ReadBuffer_.left(newline).trimmed();
        phd2ReadBuffer_.remove(0, newline + 1);
        if (line.isEmpty()) continue;
        QJsonParseError parseError;
        const auto document = QJsonDocument::fromJson(line, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            setError(error,
                     QObject::tr("PHD2 返回了无效 JSON：%1").arg(parseError.errorString()));
            return false;
        }
        const auto message = document.object();
        if (message.contains(QStringLiteral("id"))) {
            const auto requestId = message.value(QStringLiteral("id"))
                                       .toVariant().toULongLong();
            phd2Responses_.insert(requestId, message);
        } else if (phd2State_.consumeEvent(message)) {
            ++revision_;
        }
    }
    return true;
}

QString AscomDeviceSession::phd2StateText() const
{
    const auto state = phd2State_.appState();
    QString text = state;
    if (state == QStringLiteral("Stopped")) text = QObject::tr("已停止");
    else if (state == QStringLiteral("Selected")) text = QObject::tr("已选星");
    else if (state == QStringLiteral("Calibrating")) text = QObject::tr("校准中");
    else if (state == QStringLiteral("Guiding")) text = QObject::tr("导星中");
    else if (state == QStringLiteral("LostLock")) text = QObject::tr("丢星");
    else if (state == QStringLiteral("Paused")) text = QObject::tr("已暂停");
    else if (state == QStringLiteral("Looping")) text = QObject::tr("循环曝光");
    if (phd2State_.settlePhase() == Phd2ProtocolState::SettlePhase::Pending) {
        text = QObject::tr("稳定中 · %1").arg(text);
    }
    return text;
}

QString AscomDeviceSession::phd2SettleText() const
{
    switch (phd2State_.settlePhase()) {
    case Phd2ProtocolState::SettlePhase::Idle:
        return QObject::tr("未运行");
    case Phd2ProtocolState::SettlePhase::Pending:
        return QObject::tr("%1 px · %2/%3 秒 · %4")
            .arg(phd2State_.settleDistance(), 0, 'f', 2)
            .arg(phd2State_.settleElapsedSeconds(), 0, 'f', 1)
            .arg(phd2State_.settleRequiredSeconds(), 0, 'f', 1)
            .arg(phd2State_.settleStarLocked() ? QObject::tr("已锁星")
                                                : QObject::tr("未锁星"));
    case Phd2ProtocolState::SettlePhase::Succeeded:
        return QObject::tr("稳定完成 · %1 帧，丢失 %2 帧")
            .arg(phd2State_.settleTotalFrames())
            .arg(phd2State_.settleDroppedFrames());
    case Phd2ProtocolState::SettlePhase::Failed:
        return QObject::tr("稳定失败：%1").arg(phd2State_.lastError());
    }
    return {};
}

bool AscomDeviceSession::isKnownUnsupported(const QString& operation,
                                            const QString& member) const
{
    std::scoped_lock lock(capabilityMutex_);
    return unsupportedMembers_.contains(operation + QLatin1Char(':') + member);
}

void AscomDeviceSession::rememberUnsupported(const QString& operation,
                                             const QString& member,
                                             const QString& error)
{
    if (isUnsupportedFailure(error)) {
        std::scoped_lock lock(capabilityMutex_);
        unsupportedMembers_.insert(operation + QLatin1Char(':') + member);
    }
}

bool AscomDeviceSession::isPollingBackedOff(const QString& operation,
                                            const QString& member,
                                            QString* reason) const
{
    const auto key = operation + QLatin1Char(':') + member;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    std::scoped_lock lock(capabilityMutex_);
    const auto retryAt = pollingRetryAfterUtcMs_.value(key, 0);
    if (retryAt <= now) return false;
    if (reason) {
        const auto seconds = std::max<qint64>(1, (retryAt - now + 999) / 1000);
        *reason = QObject::tr("驱动连续读取失败，%1 秒后重试 %2")
                      .arg(seconds)
                      .arg(member);
    }
    return true;
}

void AscomDeviceSession::notePollingResult(const QString& operation,
                                           const QString& member, bool success,
                                           const QString& error)
{
    const auto key = operation + QLatin1Char(':') + member;
    std::scoped_lock lock(capabilityMutex_);
    if (success) {
        pollingFailureCounts_.remove(key);
        pollingRetryAfterUtcMs_.remove(key);
        return;
    }
    if (isUnsupportedFailure(error)) {
        pollingFailureCounts_.remove(key);
        pollingRetryAfterUtcMs_.remove(key);
        return;
    }
    const int failures = pollingFailureCounts_.value(key, 0) + 1;
    pollingFailureCounts_.insert(key, failures);
    if (failures < 3) return;
    // Retry transient driver failures with an exponential delay.  This keeps a
    // temporarily unavailable sensor recoverable without hammering the COM
    // driver or growing the log once per refresh tick.
    const int exponent = std::min(failures - 3, 6);
    const qint64 delayMilliseconds = std::min<qint64>(
        300'000, 5'000LL * (qint64{1} << exponent));
    pollingRetryAfterUtcMs_.insert(
        key, QDateTime::currentMSecsSinceEpoch() + delayMilliseconds);
}

void AscomDeviceSession::loadCapabilityCache()
{
    if (backendKind_ != QStringLiteral("ascom") || progId_.isEmpty()) return;
    std::scoped_lock fileLock(capabilityCacheFileMutex);
    QFile file(capabilityCachePath());
    if (!file.open(QIODevice::ReadOnly)) return;
    const auto document = QJsonDocument::fromJson(file.readAll());
    const auto entries = document.object().value(QStringLiteral("entries")).toObject();
    const auto prefix = progId_ + QLatin1Char('|') + operationType_ + QLatin1Char('|');
    std::scoped_lock lock(capabilityMutex_);
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (!it.key().startsWith(prefix)) continue;
        const auto record = it.value().toObject();
        const bool explicitlyUnsupported =
            record.value(QStringLiteral("unsupported")).toBool(false) ||
            (!record.contains(QStringLiteral("unsupported")) &&
             !record.value(QStringLiteral("supported")).toBool(true) &&
             isUnsupportedFailure(record.value(QStringLiteral("error")).toString()));
        if (explicitlyUnsupported) {
            unsupportedMembers_.insert(it.key().mid(prefix.size()).replace(
                QLatin1Char('|'), QLatin1Char(':')));
        }
    }
}

void AscomDeviceSession::recordCapability(
    const QString& operation, const QString& member, bool supported,
    qint64 elapsedMilliseconds, const QString& error)
{
    if (backendKind_ != QStringLiteral("ascom") || progId_.isEmpty()) return;
    const auto memberKey = operation + QLatin1Char(':') + member;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const bool deterministicUnsupported = !supported && isUnsupportedFailure(error);
    {
        std::scoped_lock lock(capabilityMutex_);
        const auto lastRecorded = capabilityLastRecordedUtcMs_.value(memberKey, 0);
        // Capability discovery is diagnostic metadata, not live telemetry.
        // Persist at most once every five minutes unless a definitive
        // unsupported response needs to be remembered immediately.
        if (!deterministicUnsupported && lastRecorded > 0 &&
            now - lastRecorded < 300'000) {
            return;
        }
        capabilityLastRecordedUtcMs_.insert(memberKey, now);
    }
    const auto path = capabilityCachePath();
    std::scoped_lock fileLock(capabilityCacheFileMutex);
    QJsonObject root;
    QFile input(path);
    if (input.open(QIODevice::ReadOnly)) {
        root = QJsonDocument::fromJson(input.readAll()).object();
    }
    root.insert(QStringLiteral("schemaVersion"), 2);
    auto entries = root.value(QStringLiteral("entries")).toObject();
    const auto key = progId_ + QLatin1Char('|') + operationType_ + QLatin1Char('|') +
                     operation + QLatin1Char('|') + member;
    const auto previous = entries.value(key).toObject();
    const bool previousUnsupported =
        previous.value(QStringLiteral("unsupported")).toBool(false) ||
        (!previous.contains(QStringLiteral("unsupported")) &&
         !previous.value(QStringLiteral("supported")).toBool(true) &&
         isUnsupportedFailure(previous.value(QStringLiteral("error")).toString()));
    const bool effectiveSupported = supported ||
        (!deterministicUnsupported && !previousUnsupported);
    QJsonObject record{
        {QStringLiteral("progId"), progId_},
        {QStringLiteral("deviceType"), operationType_},
        {QStringLiteral("operation"), operation},
        {QStringLiteral("member"), member},
        {QStringLiteral("supported"), effectiveSupported},
        {QStringLiteral("unsupported"), deterministicUnsupported},
        {QStringLiteral("lastAttemptSucceeded"), supported},
        {QStringLiteral("elapsedMilliseconds"), elapsedMilliseconds},
        {QStringLiteral("updatedUtc"),
         QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
    };
    if (!error.isEmpty()) record.insert(QStringLiteral("error"), error);
    entries.insert(key, record);
    root.insert(QStringLiteral("entries"), entries);
    QSaveFile output(path);
    if (output.open(QIODevice::WriteOnly)) {
        output.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
        output.commit();
    }
}

void AscomDeviceSession::initializeSimulator()
{
    simulatorValues_.clear();
    simulatorSwitches_ = {true, false, true, false};
    simulatorSwitchNames_ = {QObject::tr("主电源"), QObject::tr("加热带"),
                             QObject::tr("风扇"), QObject::tr("辅助电源")};

    simulatorValues_.insert(QStringLiteral("Name"),
                            QObject::tr("PlanetCapture 模拟%1").arg(title_));
    simulatorValues_.insert(QStringLiteral("Description"),
                            QObject::tr("用于无硬件测试的内置模拟设备"));
    simulatorValues_.insert(QStringLiteral("DriverInfo"),
                            QStringLiteral("PlanetCapture Simulator 0.3"));
    simulatorValues_.insert(QStringLiteral("DriverVersion"), QStringLiteral("0.3"));

    if (operationType_ == QStringLiteral("FilterWheel")) {
        simulatorValues_.insert(QStringLiteral("Names"),
                                QStringList{QStringLiteral("L"), QStringLiteral("R"),
                                            QStringLiteral("G"), QStringLiteral("B"),
                                            QStringLiteral("CH4")});
        simulatorValues_.insert(QStringLiteral("Position"), 0);
    } else if (operationType_ == QStringLiteral("Focuser")) {
        simulatorValues_.insert(QStringLiteral("Position"), 12000);
        simulatorValues_.insert(QStringLiteral("MaxStep"), 50000);
        simulatorValues_.insert(QStringLiteral("MaxIncrement"), 5000);
        simulatorValues_.insert(QStringLiteral("IsMoving"), false);
        simulatorValues_.insert(QStringLiteral("Absolute"), true);
        simulatorValues_.insert(QStringLiteral("TempComp"), false);
        simulatorValues_.insert(QStringLiteral("TempCompAvailable"), true);
        simulatorValues_.insert(QStringLiteral("Temperature"), 18.5);
    } else if (operationType_ == QStringLiteral("Rotator")) {
        simulatorValues_.insert(QStringLiteral("Position"), 0.0);
        simulatorValues_.insert(QStringLiteral("TargetPosition"), 0.0);
        simulatorValues_.insert(QStringLiteral("IsMoving"), false);
        simulatorValues_.insert(QStringLiteral("Reverse"), false);
        simulatorValues_.insert(QStringLiteral("CanReverse"), true);
    } else if (operationType_ == QStringLiteral("Telescope") ||
               operationType_ == QStringLiteral("Guider")) {
        simulatorValues_.insert(QStringLiteral("RightAscension"), 12.5);
        simulatorValues_.insert(QStringLiteral("Declination"), 20.0);
        simulatorValues_.insert(QStringLiteral("SiderealTime"), 12.0);
        simulatorValues_.insert(QStringLiteral("SideOfPier"), 0);
        simulatorValues_.insert(QStringLiteral("Altitude"), 45.0);
        simulatorValues_.insert(QStringLiteral("Azimuth"), 180.0);
        simulatorValues_.insert(QStringLiteral("Tracking"), false);
        simulatorValues_.insert(QStringLiteral("TrackingRate"), 0);
        simulatorValues_.insert(QStringLiteral("EquatorialSystem"), 2);
        simulatorValues_.insert(QStringLiteral("AlignmentMode"), 2);
        simulatorValues_.insert(QStringLiteral("Slewing"), false);
        simulatorValues_.insert(QStringLiteral("AtPark"), false);
        simulatorValues_.insert(QStringLiteral("IsPulseGuiding"), false);
        simulatorValues_.insert(QStringLiteral("GuideRateRightAscension"),
                                360.0 / 86164.0905 * 0.5);
        simulatorValues_.insert(QStringLiteral("GuideRateDeclination"),
                                360.0 / 86164.0905 * 0.5);
        for (const auto& capability : {"CanSlewAsync", "CanSetTracking", "CanPark",
                                       "CanUnpark", "CanPulseGuide"}) {
            simulatorValues_.insert(QString::fromLatin1(capability), true);
        }
    } else if (operationType_ == QStringLiteral("Switch")) {
        simulatorValues_.insert(QStringLiteral("MaxSwitch"), simulatorSwitches_.size());
    } else if (operationType_ == QStringLiteral("CoverCalibrator")) {
        simulatorValues_.insert(QStringLiteral("CoverState"), 3);
        simulatorValues_.insert(QStringLiteral("CalibratorState"), 1);
        simulatorValues_.insert(QStringLiteral("Brightness"), 0);
        simulatorValues_.insert(QStringLiteral("MaxBrightness"), 255);
    } else if (operationType_ == QStringLiteral("ObservingConditions")) {
        simulatorValues_.insert(QStringLiteral("Temperature"), 15.8);
        simulatorValues_.insert(QStringLiteral("Humidity"), 48.0);
        simulatorValues_.insert(QStringLiteral("Pressure"), 1012.6);
        simulatorValues_.insert(QStringLiteral("DewPoint"), 5.1);
        simulatorValues_.insert(QStringLiteral("WindSpeed"), 1.7);
        simulatorValues_.insert(QStringLiteral("CloudCover"), 12.0);
    } else if (operationType_ == QStringLiteral("Dome")) {
        simulatorValues_.insert(QStringLiteral("Azimuth"), 180.0);
        simulatorValues_.insert(QStringLiteral("ShutterStatus"), 1);
        simulatorValues_.insert(QStringLiteral("Slewing"), false);
        simulatorValues_.insert(QStringLiteral("AtHome"), false);
        simulatorValues_.insert(QStringLiteral("AtPark"), false);
        for (const auto& capability : {"CanSetAzimuth", "CanSetShutter", "CanPark",
                                       "CanFindHome", "CanSyncAzimuth"}) {
            simulatorValues_.insert(QString::fromLatin1(capability), true);
        }
    } else if (operationType_ == QStringLiteral("SafetyMonitor")) {
        simulatorValues_.insert(QStringLiteral("IsSafe"), true);
    }
}

bool AscomDeviceSession::simulatorRead(const QString& member, QVariant* value,
                                       QString* error)
{
    const auto found = simulatorValues_.constFind(member);
    if (found == simulatorValues_.constEnd()) {
        setError(error, unsupported(member));
        return false;
    }
    if (value) {
        *value = found.value();
    }
    return true;
}

bool AscomDeviceSession::simulatorWrite(const QString& member, const QVariant& value,
                                        QString* error)
{
    if (!simulatorValues_.contains(member)) {
        setError(error, unsupported(member));
        return false;
    }
    simulatorValues_[member] = value;
    return true;
}

bool AscomDeviceSession::simulatorInvoke(const QString& member,
                                         const QVariantList& arguments,
                                         QVariant* result, QString* error)
{
    const auto argInt = [&arguments](int index, int fallback = 0) {
        return index < arguments.size() ? arguments.at(index).toInt() : fallback;
    };
    const auto argDouble = [&arguments](int index, double fallback = 0.0) {
        return index < arguments.size() ? arguments.at(index).toDouble() : fallback;
    };
    if (member == QStringLiteral("Move") && operationType_ == QStringLiteral("Focuser")) {
        simulatorValues_[QStringLiteral("Position")] = std::clamp(
            argInt(0), 0, simulatorValues_.value(QStringLiteral("MaxStep")).toInt());
        return true;
    }
    if (member == QStringLiteral("Halt")) {
        simulatorValues_[QStringLiteral("IsMoving")] = false;
        simulatorValues_[QStringLiteral("Slewing")] = false;
        return true;
    }
    if (member == QStringLiteral("MoveAbsolute")) {
        const double angle = std::fmod(argDouble(0) + 360.0, 360.0);
        simulatorValues_[QStringLiteral("TargetPosition")] = angle;
        simulatorValues_[QStringLiteral("Position")] = angle;
        return true;
    }
    if (member == QStringLiteral("Move") && operationType_ == QStringLiteral("Rotator")) {
        const double angle = std::fmod(
            simulatorValues_.value(QStringLiteral("Position")).toDouble() +
                argDouble(0) + 360.0,
            360.0);
        simulatorValues_[QStringLiteral("TargetPosition")] = angle;
        simulatorValues_[QStringLiteral("Position")] = angle;
        return true;
    }
    if (member == QStringLiteral("SlewToCoordinatesAsync")) {
        simulatorValues_[QStringLiteral("RightAscension")] = argDouble(0);
        simulatorValues_[QStringLiteral("Declination")] = argDouble(1);
        return true;
    }
    if (member == QStringLiteral("CanMoveAxis")) {
        if (result) *result = argInt(0, -1) >= 0 && argInt(0, -1) <= 1;
        return true;
    }
    if (member == QStringLiteral("MoveAxis")) {
        const int axis = argInt(0, -1);
        if (axis < 0 || axis > 1 || arguments.size() < 2) return false;
        simulatorValues_[QStringLiteral("Slewing")] =
            std::abs(argDouble(1)) > 1e-12;
        return true;
    }
    if (member == QStringLiteral("AbortSlew")) {
        simulatorValues_[QStringLiteral("Slewing")] = false;
        return true;
    }
    if (member == QStringLiteral("Park") || member == QStringLiteral("Unpark")) {
        simulatorValues_[QStringLiteral("AtPark")] = member == QStringLiteral("Park");
        return true;
    }
    if (member == QStringLiteral("PulseGuide")) {
        if (arguments.size() < 2) return false;
        const double seconds = std::max(0, argInt(1)) / 1'000.0;
        const int direction = argInt(0, -1);
        const double raRate = simulatorValues_.value(
            QStringLiteral("GuideRateRightAscension")).toDouble();
        const double decRate = simulatorValues_.value(
            QStringLiteral("GuideRateDeclination")).toDouble();
        if (direction == 0 || direction == 1) {
            simulatorValues_[QStringLiteral("Declination")] =
                std::clamp(simulatorValues_.value(
                    QStringLiteral("Declination")).toDouble() +
                    (direction == 0 ? 1.0 : -1.0) * decRate * seconds,
                    -90.0, 90.0);
        } else if (direction == 2 || direction == 3) {
            double ra = simulatorValues_.value(
                QStringLiteral("RightAscension")).toDouble() +
                (direction == 2 ? 1.0 : -1.0) * raRate * seconds / 15.0;
            ra = std::fmod(ra, 24.0);
            if (ra < 0.0) ra += 24.0;
            simulatorValues_[QStringLiteral("RightAscension")] = ra;
        } else return false;
        return true;
    }
    if (member == QStringLiteral("GetSwitchName")) {
        const int id = argInt(0, -1);
        if (id >= 0 && id < simulatorSwitchNames_.size()) {
            if (result) *result = simulatorSwitchNames_.at(id);
            return true;
        }
    }
    if (member == QStringLiteral("GetSwitchDescription")) {
        const int id = argInt(0, -1);
        if (id >= 0 && id < simulatorSwitchNames_.size()) {
            if (result) {
                *result = QObject::tr("模拟通道 %1 的实时状态").arg(id + 1);
            }
            return true;
        }
    }
    if (member == QStringLiteral("GetSwitch") || member == QStringLiteral("CanWrite")) {
        const int id = argInt(0, -1);
        if (id >= 0 && id < simulatorSwitches_.size()) {
            if (result) *result = member == QStringLiteral("CanWrite") || simulatorSwitches_.at(id);
            return true;
        }
    }
    if (member == QStringLiteral("MinSwitchValue") ||
        member == QStringLiteral("MaxSwitchValue") ||
        member == QStringLiteral("SwitchStep") ||
        member == QStringLiteral("GetSwitchValue")) {
        const int id = argInt(0, -1);
        if (id >= 0 && id < simulatorSwitches_.size()) {
            if (result) {
                if (member == QStringLiteral("MinSwitchValue")) *result = 0.0;
                else if (member == QStringLiteral("MaxSwitchValue")) *result = 1.0;
                else if (member == QStringLiteral("SwitchStep")) *result = 1.0;
                else *result = simulatorSwitches_.at(id) ? 1.0 : 0.0;
            }
            return true;
        }
    }
    if (member == QStringLiteral("SetSwitch")) {
        const int id = argInt(0, -1);
        if (id >= 0 && id < simulatorSwitches_.size() && arguments.size() > 1) {
            simulatorSwitches_[id] = arguments.at(1).toBool();
            return true;
        }
    }
    if (member == QStringLiteral("SetSwitchValue")) {
        const int id = argInt(0, -1);
        if (id >= 0 && id < simulatorSwitches_.size() && arguments.size() > 1) {
            simulatorSwitches_[id] = arguments.at(1).toDouble() >= 0.5;
            return true;
        }
    }
    if (member == QStringLiteral("OpenCover")) {
        simulatorValues_[QStringLiteral("CoverState")] = 3;
        return true;
    }
    if (member == QStringLiteral("CloseCover")) {
        simulatorValues_[QStringLiteral("CoverState")] = 1;
        return true;
    }
    if (member == QStringLiteral("HaltCover")) return true;
    if (member == QStringLiteral("CalibratorOn")) {
        simulatorValues_[QStringLiteral("Brightness")] = argInt(0);
        simulatorValues_[QStringLiteral("CalibratorState")] = 3;
        return true;
    }
    if (member == QStringLiteral("CalibratorOff")) {
        simulatorValues_[QStringLiteral("Brightness")] = 0;
        simulatorValues_[QStringLiteral("CalibratorState")] = 1;
        return true;
    }
    if (member == QStringLiteral("Refresh")) return true;
    if (member == QStringLiteral("SlewToAzimuth") ||
        member == QStringLiteral("SyncToAzimuth")) {
        simulatorValues_[QStringLiteral("Azimuth")] = argDouble(0);
        return true;
    }
    if (member == QStringLiteral("OpenShutter")) {
        simulatorValues_[QStringLiteral("ShutterStatus")] = 0;
        return true;
    }
    if (member == QStringLiteral("CloseShutter")) {
        simulatorValues_[QStringLiteral("ShutterStatus")] = 1;
        return true;
    }
    if (member == QStringLiteral("FindHome")) {
        simulatorValues_[QStringLiteral("AtHome")] = true;
        simulatorValues_[QStringLiteral("Azimuth")] = 0.0;
        return true;
    }
    setError(error, unsupported(member));
    return false;
}

void AscomDeviceSession::logOperation(const char* action, const QString& member,
                                      bool success, const QString& error) const
{
    Logger::instance().write(
        success ? LogLevel::Info : LogLevel::Warning, "ascom.operation",
        std::format("type={} instance={} backend={} prog_id={} action={} member={} result={} error={}",
                    operationType_.toStdString(), instanceIndex_,
                    backendKind_.toStdString(), progId_.toStdString(), action,
                    member.toStdString(), success ? "ok" : "failed",
                    error.toStdString()));
}

} // namespace planetcapture::ui
