#include "main_window.hpp"
#include "multi_camera_workspace.hpp"
#include "telescope_profile_panel.hpp"
#include "ascom_device_session.hpp"
#include "mosaic_capture_panel.hpp"
#include "guiding_graph_widget.hpp"
#include <QAction>
#include <QButtonGroup>
#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QDir>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTimer>
#include <stdexcept>
#include <cmath>

namespace planetcapture::ui {
namespace {
void requireEquipment(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void pumpEquipment(int milliseconds = 30) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}
}

void MainWindow::runMosaicMountMotionSmokeTest(const QString& outputPath)
{
    if (qEnvironmentVariableIsEmpty("PLANETCAPTURE_TEST_SETTINGS_DIRECTORY") ||
        !qEnvironmentVariableIsSet("PLANETCAPTURE_SOFTWARE_ONLY")) { QApplication::exit(26); return; }
    QJsonObject report; QJsonArray movements; bool passed = false;
    const auto previousSession = primaryMountSession_;
    auto* previousPanel = mosaicCapturePanel_;
    // Optional integration coverage for the installed ASCOM simulator. Never
    // accept an arbitrary ProgID here: this diagnostic must not move hardware.
    const bool ascomSimulator = qEnvironmentVariableIsSet("PLANETCAPTURE_MOSAIC_TEST_ASCOM_SIMULATOR");
    auto mount = std::make_shared<AscomDeviceSession>("Isolated mosaic motion", "Telescope", "Telescope", 1);
    mount->selectBackend(ascomSimulator ? "ascom" : "simulator",
        ascomSimulator ? QStringLiteral("ASCOM.Simulator.Telescope") : QString{});
    QVariant previousRa, previousDec, previousTracking;
    bool restoreSimulator = false;
    MosaicCapturePanel::Hooks hooks;
    // Hold the planner at begin(), then exercise the real production motion
    // controller against the real serial-session API, not a copy of its loop.
    hooks.begin = [](MosaicCapturePanel::Completion) {};
    hooks.previewSnapshot = [] { QImage image(64, 64, QImage::Format_RGB32); image.fill(Qt::gray); return image; };
    MosaicCapturePanel panel(std::move(hooks));
    panel.findChild<QCheckBox*>("mosaicFastAxisMotion")->setChecked(true);
    primaryMountSession_ = mount; mosaicCapturePanel_ = &panel;
    try {
        QString connectionError;
        requireEquipment(mount->setConnected(true, &connectionError), qPrintable(connectionError));
        if (ascomSimulator) {
            QVariant atPark;
            requireEquipment(mount->read("AtPark", &atPark) && !atPark.toBool(), "ASCOM simulator must be unparked before this test");
            requireEquipment(mount->read("RightAscension", &previousRa) && mount->read("Declination", &previousDec) &&
                mount->read("Tracking", &previousTracking), "save ASCOM simulator state");
            restoreSimulator = true;
            requireEquipment(mount->write("Tracking", true), "enable simulator tracking");
        } else {
            requireEquipment(mount->write("Tracking", true), "enable internal simulator tracking");
            mount->write("RightAscension", 23.9999); mount->write("Declination", 12.5);
        }
        mosaicBaseCoordinatesValid_ = true; ++mosaicPulseGeneration_;
        mosaicPulseRa_ = {}; mosaicPulseDec_ = {}; mosaicAxisRa_ = {}; mosaicAxisDec_ = {};
        mosaicAxisRatesReady_ = false;
        panel.findChild<QPushButton*>("mosaicRun")->click();
        requireEquipment(panel.isRunning(), "motion planner fixture did not start");
        for (const auto offset : {QPointF(.015, .008), QPointF(-.015, -.008)}) {
            QVariant startRa, startDec; mount->read("RightAscension", &startRa); mount->read("Declination", &startDec);
            const double targetRa = std::fmod(startRa.toDouble() + offset.x() / 15.0 + 24.0, 24.0);
            const double targetDec = startDec.toDouble() + offset.y();
            bool done = false, okay = false; QString error; QElapsedTimer timer; timer.start();
            pulseGuideMosaicTo(targetRa, targetDec, [&](bool success, const QString& text) { done = true; okay = success; error = text; });
            while (!done && timer.elapsed() < 30000) pumpEquipment(20);
            requireEquipment(done && okay, qPrintable(QString("production move failed: %1").arg(error)));
            QVariant actualRa, actualDec; mount->read("RightAscension", &actualRa); mount->read("Declination", &actualDec);
            const double residual = std::hypot(std::remainder((actualRa.toDouble() - targetRa) * 15, 360.0) * std::cos(targetDec * 3.141592653589793 / 180.0), actualDec.toDouble() - targetDec) * 3600;
            requireEquipment(residual <= 3.001, "production controller failed arrival tolerance");
            movements.append(QJsonObject{{"eastArcseconds", offset.x() * 3600}, {"northArcseconds", offset.y() * 3600},
                {"elapsedMilliseconds", timer.elapsed()}, {"residualArcseconds", residual}});
        }
        requireEquipment(mosaicAxisRa_.calibrated && mosaicAxisDec_.calibrated, "production motion never used fast axes");
        if (!ascomSimulator) requireEquipment(mosaicPulseRa_.calibrated && mosaicPulseDec_.calibrated, "production motion never used final guide refinement");
        requireEquipment(!mount->busy(), "mount remained busy after arrival");
        report["fastRaRate"] = mosaicAxisRaRate_; report["fastDecRate"] = mosaicAxisDecRate_;
        report["coarseAndFineCalibrated"] = mosaicPulseRa_.calibrated && mosaicPulseDec_.calibrated;
        passed = true;
    } catch (const std::exception& error) { report["error"] = QString::fromUtf8(error.what()); }
    ++mosaicPulseGeneration_; mosaicBaseCoordinatesValid_ = false;
    panel.findChild<QPushButton*>("mosaicStop")->click();
    if (restoreSimulator) {
        QString restoreError;
        // Also stop on a failed diagnostic before restoring this simulator's
        // saved pointing. No real driver can be selected by the test switch.
        mount->invoke("AbortSlew");
        const bool restored = mount->invoke("SyncToCoordinates", {previousRa, previousDec}, nullptr, &restoreError) &&
            mount->write("Tracking", previousTracking, &restoreError);
        report["simulatorStateRestored"] = restored;
        if (!restored) { report["restoreError"] = restoreError; passed = false; }
    }
    if (mount->connected()) mount->setConnected(false);
    primaryMountSession_ = previousSession; mosaicCapturePanel_ = previousPanel;
    report["backend"] = ascomSimulator ? "ASCOM.Simulator.Telescope" : "internal-simulator";
    report["movements"] = movements; report["realHardwareUsed"] = false; report["result"] = passed ? "passed" : "failed";
    QDir{}.mkpath(QFileInfo(outputPath).absolutePath()); QSaveFile file(outputPath);
    const bool saved = file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson(QJsonDocument::Indented)) >= 0 && file.commit();
    QApplication::exit(passed && saved ? 0 : 26);
}

void MainWindow::runEquipmentConfigurationSmokeTest(const QString& outputPath)
{
    // Never exercise deletion or recording against a real observer's settings/SDKs.
    if (qEnvironmentVariableIsEmpty("PLANETCAPTURE_TEST_SETTINGS_DIRECTORY") ||
        !qEnvironmentVariableIsSet("PLANETCAPTURE_SOFTWARE_ONLY")) {
        QApplication::exit(25);
        return;
    }
    QJsonObject report;
    bool passed = false;
    const auto directory = QFileInfo(outputPath).absolutePath();
    QDir{}.mkpath(directory);
    try {
        requireEquipment(telescopeProfilePanel_ && devicePages_->indexOf(telescopeProfilePanel_) >= 0,
                         "optics category lives on device page");
        telescopeProfilePanel_->focalLengthControl()->setValue(2480);
        telescopeProfilePanel_->apertureControl()->setValue(180);
        requireEquipment(globalFocalLengthMillimeters() == 2480 && globalApertureMillimeters() == 180,
                         "active optical assembly supplies global calculations");
        primaryNavigation_->button(1)->click();
        deviceNavigation_->button(devicePages_->indexOf(telescopeProfilePanel_))->click();
        requireEquipment(devicePages_->currentWidget() == telescopeProfilePanel_, "telescope navigation opens the optical category");
        pumpEquipment();
        requireEquipment(grab().save(directory + "/telescope-device.png"), "save telescope page");
        report["telescopeDevicePage"] = true;

        auto* add = findChild<QAction*>("addSimulatorCameraWindow");
        requireEquipment(add && additionalCameraList_ && multiCameraWorkspace_, "camera list and add action exist");
        multiCameraWorkspace_->setRememberedCameraKeys({});
        QSettings settings;
        const QJsonObject untouched{{"additionalCameras", QJsonArray{"OtherCamera|keep"}}};
        settings.setValue("devices/connectionProfilesJson", QJsonDocument(QJsonObject{
            {"Equipment test", QJsonObject{}}, {"Other rig", untouched}}).toJson(QJsonDocument::Compact));
        settings.setValue("devices/activeConnectionProfile", "Equipment test");
        for (int index = 0; index < 3; ++index) add->trigger();
        pumpEquipment();
        refreshAdditionalCameraList();
        requireEquipment(additionalCameraList_->rowCount() == 3 && cameraInstanceSections_.size() == 3 &&
                         multiCameraWorkspace_->rememberedCameraCount() == 3,
                         "unconnected additions are listed and remembered immediately");
        QPointer<QWidget> first = cameraInstanceSections_[0];
        QPointer<QWidget> middle = cameraInstanceSections_[1];
        QPointer<QWidget> last = cameraInstanceSections_[2];
        auto* middleRemove = additionalCameraList_->cellWidget(1, 3)->findChild<QPushButton*>("removeAdditionalCameraButton");
        requireEquipment(middleRemove && middleRemove->isEnabled(), "specific unconnected row can be deleted");
        middleRemove->click();
        pumpEquipment();
        refreshAdditionalCameraList();
        requireEquipment(!middle && first && last && cameraInstanceSections_.size() == 2 &&
                         cameraInstanceSections_[0] == first && cameraInstanceSections_[1] == last &&
                         additionalCameraList_->rowCount() == 2 && multiCameraWorkspace_->rememberedCameraCount() == 2,
                         "delete middle instance, not last instance or main camera");
        report["deleteSpecificUnconnectedInstance"] = true;

        auto* connectButton = additionalCameraList_->cellWidget(0, 3)->findChild<QPushButton*>("additionalCameraListConnect");
        requireEquipment(connectButton, "connection control in list");
        connectButton->click();
        pumpEquipment(250);
        auto* firstPane = first->findChild<QWidget*>("consoleCameraInstancePanel");
        requireEquipment(firstPane && firstPane->property("connected").toBool(), "connect using camera list");
        QString error;
        requireEquipment(multiCameraWorkspace_->startSynchronizedRecording(directory + "/camera-recording", 0, &error),
                         qPrintable(error));
        pumpEquipment(120);
        refreshAdditionalCameraList();
        requireEquipment(multiCameraWorkspace_->consoleCameraBusy(firstPane) &&
                         !additionalCameraList_->cellWidget(0, 3)->findChild<QPushButton*>("removeAdditionalCameraButton")->isEnabled() &&
                         !removeAdditionalCameraInstance(first), "recording and buffer finalization prevent deletion");
        const auto stopReport = multiCameraWorkspace_->stopSynchronizedRecording();
        requireEquipment(stopReport.value("cameraCount").toInt() == 1, "stop exactly the connected auxiliary camera");
        QElapsedTimer deadline;
        deadline.start();
        while (multiCameraWorkspace_->recordingsFinalizing() && deadline.elapsed() < 10000) pumpEquipment(30);
        requireEquipment(!multiCameraWorkspace_->recordingsFinalizing(), "recording buffer fully drains");
        requireEquipment(removeAdditionalCameraInstance(first), "connected idle camera can be safely removed");
        pumpEquipment();
        requireEquipment(!first && last && multiCameraWorkspace_->connectedCameraLabels().isEmpty(),
                         "deleted connected camera stops frames and releases its instance");
        requireEquipment(removeAdditionalCameraInstance(last), "remove remaining instance");
        pumpEquipment();
        report["recordingDeletionGuardAndSafeDisconnect"] = true;

        multiCameraWorkspace_->setRememberedCameraKeys({"UnavailableTestCamera|not-installed"});
        refreshAdditionalCameraList();
        requireEquipment(additionalCameraList_->rowCount() == 1 && cameraInstanceSections_.empty(),
                         "saved unavailable hardware is listed without connecting SDK");
        auto* savedRemove = additionalCameraList_->cellWidget(0, 3)->findChild<QPushButton*>("removeAdditionalCameraButton");
        savedRemove->click();
        pumpEquipment();
        refreshAdditionalCameraList();
        requireEquipment(additionalCameraList_->rowCount() == 0 && multiCameraWorkspace_->rememberedCameraCount() == 0,
                         "saved-only camera can be removed permanently");
        const auto profiles = QJsonDocument::fromJson(settings.value("devices/connectionProfilesJson").toByteArray()).object();
        requireEquipment(profiles["Other rig"].toObject() == untouched &&
                         profiles["Equipment test"].toObject()["additionalCameras"].toArray().isEmpty(),
                         "remove connection record from active rig only");
        report["deleteSavedUnavailableInstanceAndPreserveOtherRigs"] = true;

        // Leave a populated device-page screenshot as a layout artifact.
        add->trigger();
        pumpEquipment();
        primaryPages_->setCurrentIndex(1);
        devicePages_->setCurrentIndex(0);
        pumpEquipment();
        auto* cameraScroll = findChild<QScrollArea*>("cameraDeviceScroll");
        requireEquipment(cameraScroll, "camera settings page scrolls when device list grows");
        cameraScroll->ensureWidgetVisible(additionalCameraList_, 10, 10);
        pumpEquipment();
        requireEquipment(grab().save(directory + "/additional-camera-list.png"), "save camera device list page");
        additionalCameraList_->cellWidget(0, 3)->findChild<QPushButton*>("additionalCameraListConnect")->click();
        pumpEquipment();
        auto* cameraNav = deviceNavigation_->button(0);
        requireEquipment(cameraNav->property("categoryConnected").toBool(), "auxiliary-only camera badge");
        auto* filterPage = devicePages_->widget(1);
        auto* filterRow = filterPage->findChild<QFrame*>("deviceInstance");
        auto* filterDriver = filterRow->findChild<QComboBox*>("deviceInstanceDriver");
        filterDriver->setCurrentIndex(filterDriver->findData(QStringLiteral("simulator")));
        filterRow->findChild<QPushButton*>("deviceInstanceConnect")->click();
        pumpEquipment();
        requireEquipment(deviceNavigation_->button(1)->property("categoryConnected").toBool(), "peripheral badge");
        startDemo();
        rememberCameraConnection_->setChecked(true);
        saveDeviceConnectionProfile(tr("工作台测试套装"));
        auto other = currentDeviceConnectionProfile();
        other["mainCamera"] = QJsonObject{{"displayName","Offline camera B"},{"deviceId","missing"},{"driverKey","missing"},{"remembered",true}};
        other["additionalCameras"] = QJsonArray{"Missing camera|offline"};
        other["peripherals"] = QJsonArray{};
        auto suites = QJsonDocument::fromJson(settings.value("devices/connectionProfilesJson").toByteArray()).object();
        suites.insert("Offline suite", other);
        settings.setValue("devices/connectionProfilesJson", QJsonDocument(suites).toJson());
        refreshDeviceConnectionProfiles("Offline suite");
        deviceNavigation_->button(devicePages_->indexOf(deviceOverview_))->click();
        pumpEquipment();
        requireEquipment(deviceOverview_->isAncestorOf(deviceConnectionProfileSelector_) &&
            deviceOverviewTable_->item(0, 1)->text() == "Offline camera B" &&
            deviceOverviewTable_->item(0, 2)->text() == QString::fromStdString(connectedCameraName_),
            "selected offline camera and actual connected model shown independently");
        deviceSearchControl_->setText("Missing camera");
        requireEquipment(deviceOverviewTable_->rowCount() == 1, "overview model search");
        deviceSearchControl_->clear();
        connectedDevicesOnly_->setChecked(true);
        requireEquipment(deviceOverviewTable_->rowCount() == 3, "overview shows three actual connections");
        connectedDevicesOnly_->setChecked(false);
        deviceConnectionProfileSelector_->setCurrentText(tr("工作台测试套装"));
        pumpEquipment();
        requireEquipment(grab().save(directory + "/equipment-overview.png"), "save populated overview");
        const auto savedConfigurations = settings.value("devices/connectionProfilesJson").toByteArray();
        disconnectDevicesButton_->click();
        QElapsedTimer waitDisconnect; waitDisconnect.start();
        while (disconnectingDevices_ && waitDisconnect.elapsed() < 10000) pumpEquipment();
        requireEquipment(!disconnectingDevices_ && !cameraNav->property("categoryConnected").toBool() &&
            !deviceNavigation_->button(1)->property("categoryConnected").toBool() &&
            !disconnectDevicesButton_->isEnabled() && connectRememberedDevicesButton_->isEnabled() &&
            stateMachine_.state() == DeviceState::Disconnected &&
            settings.value("devices/connectionProfilesJson").toByteArray() == savedConfigurations,
            "disconnect main, auxiliary and peripheral while retaining suites");
        report["overviewAndDisconnect"] = true;
        removeAdditionalCameraInstance(cameraInstanceSections_.front());
        pumpEquipment();
        auto* scriptPage = findChild<QGroupBox*>("sequenceScriptPanel");
        primaryNavigation_->button(primaryPages_->indexOf(scriptPage))->click();
        auto* tabs = scriptPage->findChild<QTabWidget*>("sequenceScriptViews");
        auto* steps = scriptPage->findChild<QTableWidget*>("sequenceStepsTable");
        const auto original = scriptEditor_->toPlainText();
        tabs->setCurrentIndex(1);
        scriptEditor_->setPlainText("# Session\n  gain 9  # original\nWAIT 20\n");
        tabs->setCurrentIndex(0);
        requireEquipment(steps->rowCount() == 3 && steps->item(1, 1)->text() == "9", "source to step editor");
        steps->item(1, 1)->setText("123");
        requireEquipment(scriptEditor_->toPlainText().contains("  gain 123  # original"), "argument edit preserves comments");
        auto* library = scriptPage->findChild<QTreeWidget*>("sequencePartLibrary");
        auto* search = scriptPage->findChild<QLineEdit*>("sequencePartSearch");
        search->setText("CAPTURE_FRAMES");
        const auto captureParts = library->findItems(tr("按帧录像"), Qt::MatchExactly | Qt::MatchRecursive);
        requireEquipment(captureParts.size() == 1 && !captureParts.front()->isHidden(), "search palette by command");
        library->setCurrentItem(captureParts.front());
        scriptPage->findChild<QLineEdit*>("sequenceActionArguments")->setText("41");
        steps->selectRow(1);
        scriptPage->findChild<QPushButton*>("sequenceInsertActionButton")->click();
        requireEquipment(steps->currentRow() == 2 && steps->item(2, 1)->text() == "41", "insert after selected step");
        scriptPage->findChild<QPushButton*>("sequenceStepDown")->click();
        requireEquipment(steps->currentRow() == 3 && steps->item(3, 1)->text() == "41", "move down");
        scriptPage->findChild<QPushButton*>("sequenceStepUp")->click();
        requireEquipment(steps->currentRow() == 2 && steps->item(2, 1)->text() == "41", "move up");
        scriptPage->findChild<QPushButton*>("sequenceStepRemove")->click();
        requireEquipment(scriptEditor_->toPlainText() == "# Session\n  gain 123  # original\nWAIT 20\n" &&
            settings.value("sequence/editorTextV1").toString() == scriptEditor_->toPlainText(), "deletion and persistence");
        const auto dropAt = [steps](QMimeData* payload, Qt::DropAction action, QPoint point) {
            std::unique_ptr<QMimeData> data(payload);
            if (!data) return false;
            QDragEnterEvent enter(point, action, data.get(), Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(steps->viewport(), &enter);
            if (!enter.isAccepted()) return false;
            QDragMoveEvent move(point, action, data.get(), Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(steps->viewport(), &move);
            QDropEvent drop(point, action, data.get(), Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(steps->viewport(), &drop);
            return drop.isAccepted() && drop.dropAction() == action;
        };
        const auto partDrag = [library] {
            return library->model()->mimeData({library->currentIndex()});
        };
        const auto rowDrag = [steps](int row) {
            return steps->model()->mimeData({steps->model()->index(row, 0)});
        };
        const auto beforeRow = [steps](int row) { return QPoint(24, steps->rowViewportPosition(row)+2); };
        const QPoint bottom(24, steps->viewport()->height()-4);
        requireEquipment(dropAt(partDrag(), Qt::CopyAction, beforeRow(0)) &&
            scriptEditor_->toPlainText().startsWith("CAPTURE_FRAMES 41\n# Session"), "drag part to first slot");
        requireEquipment(dropAt(rowDrag(0), Qt::MoveAction, beforeRow(3)) &&
            scriptEditor_->toPlainText() == "# Session\n  gain 123  # original\nCAPTURE_FRAMES 41\nWAIT 20\n",
            "move down by multiple rows without losing intervening steps");
        requireEquipment(dropAt(rowDrag(2), Qt::MoveAction, beforeRow(1)) &&
            scriptEditor_->toPlainText().startsWith("# Session\nCAPTURE_FRAMES 41\n  gain 123"), "drag row upwards");
        const auto beforeNoOp = scriptEditor_->toPlainText();
        requireEquipment(dropAt(rowDrag(1), Qt::MoveAction, beforeRow(2)) &&
            scriptEditor_->toPlainText() == beforeNoOp, "drop beside same row");
        requireEquipment(dropAt(partDrag(), Qt::CopyAction, beforeRow(2)), "drag between rows");
        requireEquipment(dropAt(rowDrag(0), Qt::MoveAction, bottom) &&
            scriptEditor_->toPlainText().endsWith("WAIT 20\n# Session\n"), "drag comment to end");
        scriptEditor_->clear();
        requireEquipment(dropAt(partDrag(), Qt::CopyAction, bottom) && steps->rowCount() == 1,
            "drag into empty script");
        requireEquipment(dropAt(partDrag(), Qt::CopyAction, bottom) &&
            scriptEditor_->toPlainText() == "CAPTURE_FRAMES 41\nCAPTURE_FRAMES 41\n" &&
            settings.value("sequence/editorTextV1").toString() == scriptEditor_->toPlainText(),
            "reuse palette and persist both copies");
        auto* stale = rowDrag(1);
        scriptEditor_->setPlainText("WAIT 5\nWAIT 10\n");
        requireEquipment(!dropAt(stale, Qt::MoveAction, beforeRow(0)) &&
            scriptEditor_->toPlainText() == "WAIT 5\nWAIT 10\n", "reject stale row drag");
        search->clear();
        report["dragDropSequence"] = true;
        scriptEditor_->setPlainText("GAIN 10\nWAIT 2\n");
        search->setText("REPEAT");
        requireEquipment(dropAt(partDrag(), Qt::CopyAction, beforeRow(1)) &&
            scriptEditor_->toPlainText() == "GAIN 10\nREPEAT 2\nEND\nWAIT 2\n", "insert paired loop");
        requireEquipment(dropAt(rowDrag(3), Qt::MoveAction, beforeRow(2)) &&
            scriptEditor_->toPlainText() == "GAIN 10\nREPEAT 2\nWAIT 2\nEND\n", "move action inside loop");
        requireEquipment(dropAt(rowDrag(1), Qt::MoveAction, beforeRow(0)) &&
            scriptEditor_->toPlainText() == "REPEAT 2\nWAIT 2\nEND\nGAIN 10\n", "move intact subtree");
        steps->selectRow(0);
        scriptPage->findChild<QPushButton*>("sequenceStepRemove")->click();
        requireEquipment(scriptEditor_->toPlainText() == "GAIN 10\n", "remove intact subtree");
        search->clear();
        report["nestedDragDrop"] = true;
        scriptEditor_->setReadOnly(true);
        requireEquipment(!steps->isEnabled(), "step editor locked while running");
        scriptEditor_->setReadOnly(false);
        scriptEditor_->setPlainText("GROUP Moon\n  ON_CAPTURE 2\n    WAIT_SECONDS 1\n  END\n  REPEAT 3\n    CAPTURE_FRAMES 100\n  END\nEND\n");
        for (int i=0; i<library->topLevelItemCount(); ++i) {
            auto* category = library->topLevelItem(i);
            category->setExpanded(category->text(0) == tr("指令集") || category->text(0) == tr("循环条件") ||
                                  category->text(0) == tr("触发器"));
        }
        steps->selectRow(4);
        pumpEquipment();
        requireEquipment(grab().save(directory + "/script-page.png"), "save visual script page");
        scriptEditor_->setPlainText(original);
        report["scriptEditingRoundTrip"] = true;
        primaryNavigation_->button(0)->click();
        auto* guide = findChild<QDockWidget*>("guidingDock");
        guide->setFloating(true);
        guide->resize(825, 565);
        guide->show();
        guideStatus_->setText(tr("未导星"));
        pumpEquipment();
        const int baseline = guidingGraphWidget_->width();
        guideStatus_->setText(QStringLiteral("RA -1.88 px / 0 ms · DEC -1.50 px / 0 ms · 相机帧 #224574（样本 10009）· 位于导星死区内，不校正。").repeated(3));
        pumpEquipment();
        requireEquipment(guideStatus_->wordWrap() && baseline > 150 &&
            baseline == guidingGraphWidget_->width(), "long guide telemetry must not change graph width");
        report["guidingGraphWidthLongAndShortPx"] = baseline;
        requireEquipment(guide->grab().save(directory + "/guiding-layout.png"), "save guiding layout");
        passed = true;
    } catch (const std::exception& exception) {
        report["error"] = QString::fromUtf8(exception.what());
    }
    report["result"] = passed ? "passed" : "failed";
    QSaveFile file(outputPath);
    const bool saved = file.open(QIODevice::WriteOnly) &&
        file.write(QJsonDocument(report).toJson(QJsonDocument::Indented)) >= 0 && file.commit();
    QApplication::exit(passed && saved ? 0 : 25);
}
}
