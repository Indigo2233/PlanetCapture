#include "main_window.hpp"
#include "ascom_operation_panel.hpp"
#include "camera_control_panel.hpp"
#include "automation_controls.hpp"
#include "multi_camera_workspace.hpp"
#include "remote_control_server.hpp"
#include "target_planner_panel.hpp"
#include "mosaic_capture_panel.hpp"
#include <QFrame>
#include <QJsonDocument>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QUuid>
#include <QElapsedTimer>
#include <QPlainTextEdit>
#include <QCryptographicHash>

namespace planetcapture::ui {
namespace {
struct Action {
    QJsonObject descriptor;
    QWidget* scope{};
    QWidget* control{};
    std::shared_ptr<AscomDeviceSession> session;
};
QJsonArray buttonFields(QWidget* panel,const QString& button)
{
    const QHash<QString,QStringList> inputs{
        {"filterMoveButton",{"filterTargetCombo"}}, {"focuserMoveButton",{"focuserTargetSpin"}},
        {"rotatorMoveButton",{"rotatorTargetSpin"}}, {"mountSlewButton",{"mountRaTarget","mountDecTarget"}},
        {"mountLoadTargetButton",{"mountCommonTargetCombo"}},
        {"calibratorOnButton",{"calibratorBrightnessSpin"}},
        {"domeSlewButton",{"domeAzimuthSpin"}}, {"domeSyncButton",{"domeAzimuthSpin"}}};
    auto names=inputs.value(button);
    if(button.startsWith("mountGuide_"))names={"mountPulseDurationSpin","mountSlewRateCombo"};
    if(button.startsWith("guidePulse_"))names={"guiderDurationSpin"};
    QJsonArray fields;
    for(const auto& name:names)if(auto* w=panel->findChild<QWidget*>(name))fields.append(automationField(w));
    return fields;
}
QVector<Action> deviceActions(MainWindow* window)
{
    QVector<Action> actions;
    for (auto* row : window->findChildren<QFrame*>("deviceInstance")) {
        AscomOperationPanel* panel = nullptr;
        for (auto* w : row->findChildren<QWidget*>())
            if (auto* p = dynamic_cast<AscomOperationPanel*>(w)) { panel = p; break; }
        if (!panel) continue;
        auto session = panel->session();
        const QString prefix = "device/" + session->operationType() + "/" + QString::number(session->instanceIndex()) + "/";
        auto add = [&](QWidget* control, const QString& label, QJsonArray fields) {
            actions.append({{{"id", prefix + control->objectName()},
                              {"label", session->title() + " " + QString::number(session->instanceIndex()) + " · " + label},
                              {"fields", fields}, {"available", true}}, panel, control, session});
        };
        for (auto* b : panel->findChildren<QPushButton*>())
            if (!b->objectName().isEmpty()) add(b, b->text(), buttonFields(panel,b->objectName()));
        if(auto* combo=panel->findChild<QComboBox*>("mountTrackingRateCombo")) {
            auto field=automationField(combo,"value");field.insert("label",QStringLiteral("跟踪速率"));
            add(combo,QStringLiteral("设置跟踪速率"),{field});
        }
        for (auto* box : panel->findChildren<QCheckBox*>()) {
            if (box->objectName().isEmpty()) continue;
            auto field = automationField(box); field.insert("name", "value");
            add(box, box->text(), {field});
        }
        for (auto* spin : panel->findChildren<QDoubleSpinBox*>()) {
            if (!spin->objectName().startsWith("switchValue_")) continue;
            auto field = automationField(spin); field.insert("name", "value");
            field.insert("label", QStringLiteral("数值"));
            add(spin, QStringLiteral("设置通道 %1 数值").arg(spin->objectName().mid(12).toInt()+1), {field});
        }
        auto* connect = row->findChild<QPushButton*>("deviceInstanceConnect");
        if (connect) {
            for (const bool on : {true, false})
                actions.append({{{"id", prefix + (on ? "connect" : "disconnect")},
                    {"label", session->title() + " " + QString::number(session->instanceIndex()) + (on ? " · 连接" : " · 断开")},
                    {"fields", QJsonArray{}}, {"available", true}}, row, connect, session});
        }
    }
    return actions;
}
}
void MainWindow::startLauncherAutomation(quint16 port)
{
    remotePortControl_->setValue(port);
    ensureRemoteControlServer();
    if (!remoteServer_->isRunning()) toggleRemoteControl();
}
void MainWindow::finishLauncherAction(const QString& action, bool success, const QString& message)
{
    if (launcherJob_.value("action") != action || launcherJob_.value("phase") != "running") return;
    if(safetyShutdownActive_){success=false;launcherJob_.insert("message",tr("安全联锁已触发，自动流程已停止"));}
    else launcherJob_.insert("message", message);
    launcherJob_.insert("phase", success ? "completed" : "failed");
}
QJsonObject MainWindow::launcherAutomationRequest(const QString& route, const QJsonObject& body)
{
    if (route == "job") return {{"ok", true}, {"job", launcherJob_}};
    const auto actions = deviceActions(this);
    QVector<std::pair<QString, CameraControlPanel*>> cameraPanels;
    cameraPanels.append({QStringLiteral("camera-settings/main/"),cameraControlPanel_});
    QHash<QString,int> cameraOccurrences;
    for(auto* w:findChildren<QWidget*>("consoleCameraInstancePanel")) {
        for(auto* child:w->findChildren<QWidget*>())if(auto* p=dynamic_cast<CameraControlPanel*>(child)) {
            const auto key=w->property("cameraDeviceKey").toString();
            const auto identity=key+"#"+QString::number(++cameraOccurrences[key]);
            const auto prefix="camera-settings/"+QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(),QCryptographicHash::Sha256).toHex().left(20))+"/";
            p->setProperty("automationDisplayName",w->property("cameraDisplayName"));
            cameraPanels.append({prefix,p});break;
        }
    }
    if (route == "catalog") {
        QJsonArray catalog;
        auto add = [&](const QString& id, const QString& label, QJsonArray fields = {}, bool available = true) {
            catalog.append(QJsonObject{{"id", id}, {"label", label}, {"fields", fields}, {"available", available}});
        };
        add("camera/connect", tr("主相机 · 连接"));
        add("camera/preview", tr("主相机 · 开始预览"));
        add("camera/stopPreview", tr("主相机 · 停止预览"));
        add("camera/disconnect", tr("主相机 · 断开"));
        add("capture", tr("主控台 · 拍摄一段（使用当前拍摄设置）"));
        add("autorun", tr("主控台 · 序列拍摄（使用已保存序列）"));
        add("script", tr("主控台 · 执行已保存脚本"));
        auto focusFields = [](QComboBox* selector, QSpinBox* step, QSpinBox* settle) {
            auto a = automationField(selector, "focuser"); a.insert("label", QStringLiteral("电调焦实例"));
            auto b = automationField(step, "step"); b.insert("label", QStringLiteral("扫描步长"));
            auto c = automationField(settle, "settleMs"); c.insert("label", QStringLiteral("停稳等待 (ms)"));
            return QJsonArray{a,b,c};
        };
        add("autofocus", tr("主控台 · 自动调焦"), focusFields(autofocusFocuserSelector_, autofocusStep_, autofocusSettleMilliseconds_));
        add("tuning", tr("主控台 · 自动调谐"), focusFields(tuningFocuserSelector_, tuningStep_, tuningSettleMilliseconds_));
        add("sun/slew", tr("指向页 · 指向太阳并跟踪"));
        add("sun/center", tr("太阳位置居中（等待 PlanetCapture 实现）"), {}, false);
        add("wait", tr("等待"), {QJsonObject{{"name", "seconds"}, {"label", tr("秒")}, {"type", "number"}, {"minimum", 0}, {"maximum", 86400}, {"decimals", 0}, {"value", 5}}});
        for (const auto& a : actions) catalog.append(a.descriptor);
        for(const auto& [prefix,panel]:cameraPanels)if(panel)for(const auto& entry:panel->automationActions()){
            auto a=entry.toObject();a.insert("id",prefix+a.value("id").toString());
            a.insert("label",(prefix.contains("/main/")?tr("主相机"):panel->property("automationDisplayName").toString())+" · "+a.value("label").toString());catalog.append(a);
        }
        if(multiCameraWorkspace_)for(const auto& a:multiCameraWorkspace_->automationActions())catalog.append(a);
        QJsonArray profiles;
        for (int i=0; i<deviceConnectionProfileSelector_->count(); ++i) profiles.append(deviceConnectionProfileSelector_->itemText(i));
        return {{"ok", true}, {"version", 1}, {"profiles", profiles},
                {"selectedProfile", deviceConnectionProfileSelector_->currentText()}, {"actions", catalog}};
    }
    auto fail = [](const QString& message) { return QJsonObject{{"ok", false}, {"error", message}}; };
    if(safetyShutdownActive_)return fail(tr("安全联锁已触发，请在 PlanetCapture 检查并恢复状态"));
    if (launcherJob_.value("phase") == "running") return fail(tr("上一动作尚未完成"));
    if (autofocusActive_ || autofocusFinalizing_ || !autofocusButton_->isEnabled() ||
        autoTuningActive_ || autoTuningStarting_ || autoTuningFinalizing_ || autorunActive_ ||
        scriptActive_ || scriptStartPending_ || recordingFinalizing_ ||
        stateMachine_.state() == DeviceState::Recording ||
        (mosaicCapturePanel_ && mosaicCapturePanel_->isRunning())) return fail(tr("PlanetCapture 正在执行其他任务"));
    const auto id = body.value("action").toString();
    const auto params = body.value("parameters").toObject();
    if (id == "sun/center") return fail(tr("太阳居中尚未实现"));
    if (id == "sun/slew" && !params.value("solarSafetyConfirmed").toBool()) return fail(tr("请先在启动器确认太阳光路安全"));
    launcherJob_ = {{"id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
                     {"action", id}, {"phase", "running"}, {"message", tr("执行中")}};
    const auto jobId = launcherJob_.value("id");
    auto finish = [this, id, jobId](bool success, const QString& message) {
        if (launcherJob_.value("id") == jobId) finishLauncherAction(id, success, message);
    };
    auto reply = [this] { return QJsonObject{{"ok", true}, {"job", launcherJob_}}; };
    auto rejected = [&](const QString& message) { finish(false, message); return fail(message); };
    auto watch = [this, finish, jobId](std::function<bool()> busy, std::function<QString()> failure, int timeoutMs) {
        auto* timer = new QTimer(this); timer->setInterval(200);
        auto elapsed = std::make_shared<QElapsedTimer>(); elapsed->start();
        connect(timer, &QTimer::timeout, this, [this, timer, elapsed, busy, failure, finish, jobId, timeoutMs] {
            if (launcherJob_.value("id") != jobId || launcherJob_.value("phase") != "running") { timer->deleteLater(); return; }
            if (elapsed->elapsed() > timeoutMs) { finish(false, tr("动作超时；请在 PlanetCapture 检查设备当前状态")); timer->deleteLater(); return; }
            if (busy()) return;
            const auto error = failure(); finish(error.isEmpty(), error.isEmpty() ? tr("动作完成") : error);
            timer->deleteLater();
        }); timer->start();
    };
    if (id == "profile/connect") {
        const auto name = params.value("profile").toString();
        const auto index = deviceConnectionProfileSelector_->findText(name);
        if (index < 0 || !connectRememberedDevicesButton_->isEnabled()) return rejected(tr("设备预设不存在或连接队列正忙"));
        bool anyConnected = camera_->isConnected();
        for (const auto& a : actions) anyConnected = anyConnected || a.session->connected();
        if (anyConnected && deviceConnectionProfileSelector_->currentText() != name)
            return rejected(tr("切换设备预设前请先断开已有设备"));
        const auto saved = QJsonDocument::fromJson(QSettings{}.value("devices/connectionProfilesJson").toByteArray()).object().value(name).toObject();
        deviceConnectionProfileSelector_->setCurrentIndex(index);
        applyDeviceConnectionProfile(name);
        const auto main = saved.value("mainCamera").toObject();
        if (main.value("remembered").toBool() &&
            (cameraSelector_->currentData(Qt::UserRole).toString() != main.value("deviceId").toString() ||
             cameraSelector_->currentData(Qt::UserRole+1).toString() != main.value("driverKey").toString()))
            return rejected(tr("预设主相机未找到，已停止连接"));
        for (const auto& entry : saved.value("peripherals").toArray()) {
            const auto item = entry.toObject(); bool found = false;
            for (auto* row : findChildren<QFrame*>("deviceInstance")) {
                if (row->property("operationType") != item.value("operationType").toVariant() ||
                    row->property("instanceIndex").toInt() != item.value("instance").toInt()) continue;
                auto* driver = row->findChild<QComboBox*>("deviceInstanceDriver");
                found = driver && driver->currentData(Qt::UserRole+1).toString() == item.value("progId").toString();
            }
            if (!found) return rejected(tr("预设外设驱动缺失，已停止连接"));
        }
        connectRememberedDevicesButton_->click();
        watch([this] { return !connectRememberedDevicesButton_->isEnabled(); }, [this, saved] {
            if (saved.value("mainCamera").toObject().value("remembered").toBool() && !camera_->isConnected()) return tr("主相机连接失败");
            for (const auto& entry : saved.value("peripherals").toArray()) {
                const auto item = entry.toObject(); bool connected = false;
                for (const auto& a : deviceActions(this))
                    if (a.session->operationType() == item.value("operationType").toString() &&
                        a.session->instanceIndex() == item.value("instance").toInt()) connected = a.session->connected();
                if (!connected) return tr("设备连接失败：%1 %2").arg(item.value("operationType").toString()).arg(item.value("instance").toInt());
            }
            // Additional-camera sessions are part of the preset, too.
            if (multiCameraWorkspace_) {
                int n = 0; for (const auto& d : multiCameraWorkspace_->diagnostics()) if (d.toObject().value("connected").toBool()) ++n;
                if (n < saved.value("additionalCameras").toArray().size()) return tr("附加相机尚未全部连接");
            }
            return QString{};
        }, 300'000); return reply();
    }
    if (id == "wait") {
        const double seconds = params.value("seconds").toDouble(-1);
        if (seconds < 0 || seconds > 86400 || std::floor(seconds) != seconds) return rejected(tr("等待秒数无效"));
        QTimer::singleShot(static_cast<int>(seconds*1000), this, [finish] { finish(true, {}); }); return reply();
    }
    if (id == "sun/slew") { targetPlannerPanel_->slewSunForAutomation(finish); return reply(); }
    if(id.startsWith("additional-camera/")&&multiCameraWorkspace_){multiCameraWorkspace_->runAutomationAction(id,params,finish);return reply();}
    for(const auto& [prefix,panel]:cameraPanels)if(panel&&id.startsWith(prefix)){
        const auto [ok,message]=panel->runAutomationAction(id.mid(prefix.size()),params);finish(ok,message);return reply();
    }
    if (id.startsWith("camera/")) {
        if (id == "camera/connect") { if (!camera_->isConnected()) connectCamera(); }
        else if (id == "camera/disconnect") { if (camera_->isConnected()) disconnectCamera(); }
        else if (id == "camera/preview") { if (!camera_->isStreaming()) startPreview(); }
        else if (id == "camera/stopPreview") { if (camera_->isStreaming()) stopPreview(); }
        else return rejected(tr("未知相机动作"));
        const bool success = id == "camera/disconnect" ? !camera_->isConnected() :
            id == "camera/stopPreview" ? !camera_->isStreaming() :
            id == "camera/preview" ? camera_->isStreaming() : camera_->isConnected();
        finish(success, messageLabel_->text()); return reply();
    }
    if (id == "autofocus" || id == "tuning") {
        auto* selector = id == "autofocus" ? autofocusFocuserSelector_ : tuningFocuserSelector_;
        auto* step = id == "autofocus" ? autofocusStep_ : tuningStep_;
        auto* settle = id == "autofocus" ? autofocusSettleMilliseconds_ : tuningSettleMilliseconds_;
        const int index = params.value("focuser").toInt(selector->currentIndex());
        const int stepValue = params.value("step").toInt(step->value());
        const int settleValue = params.value("settleMs").toInt(settle->value());
        if (index < 0 || index >= selector->count() || stepValue < step->minimum() || stepValue > step->maximum() ||
            settleValue < settle->minimum() || settleValue > settle->maximum()) return rejected(tr("调焦或调谐参数超出范围"));
        selector->setCurrentIndex(index); step->setValue(stepValue); settle->setValue(settleValue);
        if (id == "autofocus") toggleAutofocus(); else toggleAutoTuning();
        watch([this, id] { return id == "autofocus" ? autofocusActive_ || autofocusFinalizing_ || !autofocusButton_->isEnabled() :
            autoTuningActive_ || autoTuningStarting_ || autoTuningFinalizing_; }, [this, id] {
            return id == "autofocus" ? autofocusStatus_->text() : tuningStatus_->text();
        }, 3'600'000); return reply();
    }
    if (id == "autorun" || id == "script" || id == "capture") {
        if (id == "autorun") startAutorun();
        else if (id == "script") startSequenceScript();
        else startRecording();
        if (id == "capture" && stateMachine_.state() != DeviceState::Recording) return rejected(messageLabel_->text());
        watch([this] { return autorunActive_ || scriptActive_ || scriptStartPending_ ||
            recordingFinalizing_ || stateMachine_.state() == DeviceState::Recording; }, [this,id] {
                return id == "capture" ? (recorderFailed_.load() ? tr("录像写入失败") : QString{}) :
                    id == "autorun" ? automationStatus_->text() : scriptStatus_->text();
            }, 7*24*3600*1000); return reply();
    }
    for (const auto& a : actions) {
        if (a.descriptor.value("id") != id) continue;
        if (a.session->busy() || !a.control->isEnabled()) return rejected(tr("设备正忙或动作不可用"));
        const auto session = a.session;
        if (id.endsWith("/connect") || id.endsWith("/disconnect")) {
            const bool desired = id.endsWith("/connect");
            if (session->connected() == desired) finish(true, tr("设备已处于目标连接状态"));
            else { static_cast<QPushButton*>(a.control)->click();
                watch([session] { return session->busy(); }, [session,desired] { return session->connected() == desired ? QString{} : QObject::tr("设备连接状态未达到目标"); }, 180'000); }
            return reply();
        }
        if (!session->connected()) return rejected(tr("设备尚未连接"));
        const auto beforeActionId = session->actionSnapshot().id;
        auto* errorLabel = a.scope->findChild<QLabel*>("operationErrorLabel");
        if (errorLabel) errorLabel->clear();
        if (auto* b = qobject_cast<QPushButton*>(a.control)) {
            const auto error = applyAutomationFields(a.scope, a.descriptor.value("fields").toArray(), params);
            if (!error.isEmpty()) return rejected(error);
            b->click();
        } else if (auto* box = qobject_cast<QCheckBox*>(a.control)) {
            if (!params.value("value").isBool()) return rejected(tr("需要开关值"));
            box->setChecked(params.value("value").toBool());
        } else if (auto* spin = qobject_cast<QDoubleSpinBox*>(a.control)) {
            const double value = params.value("value").toDouble(std::numeric_limits<double>::quiet_NaN());
            if (!std::isfinite(value) || value < spin->minimum() || value > spin->maximum()) return rejected(tr("通道数值无效"));
            spin->setValue(value); QMetaObject::invokeMethod(spin, "editingFinished", Qt::DirectConnection);
        } else if(auto* combo=qobject_cast<QComboBox*>(a.control)) {
            const int index=params.value("value").toInt(-1);
            if(index<0||index>=combo->count())return rejected(tr("跟踪速率选项无效"));
            combo->setCurrentIndex(index);
        }
        const QPointer<QLabel> guardedError(errorLabel);
        auto* operationPanel = dynamic_cast<AscomOperationPanel*>(a.scope);
        const QPointer<QWidget> guardedScope(a.scope);
        watch([session, guardedScope, operationPanel] { return session->busy() ||
            (guardedScope && operationPanel && operationPanel->automationBusy()); },
            [guardedError, session, beforeActionId] {
                const auto state = session->actionSnapshot();
                if (state.id > beforeActionId) {
                    if (state.phase == DeviceActionPhase::Completed) return QString{};
                    if (state.phase == DeviceActionPhase::Failed || state.phase == DeviceActionPhase::TimedOut || state.phase == DeviceActionPhase::Cancelled)
                        return state.message.empty()?QStringLiteral("设备动作未成功完成"):QString::fromStdString(state.message);
                }
                return guardedError ? guardedError->text() : QStringLiteral("设备面板已关闭");
            }, 300'000);
        return reply();
    }
    return rejected(tr("动作不存在，请重新读取动作列表"));
}
}
