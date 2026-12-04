#include "phd2_protocol.hpp"

namespace planetcapture::ui {

void Phd2ProtocolState::reset()
{
    appState_ = QStringLiteral("Stopped");
    lastEvent_.clear();
    lastError_.clear();
    settlePhase_ = SettlePhase::Idle;
    settleDistance_ = 0.0;
    settleElapsedSeconds_ = 0.0;
    settleRequiredSeconds_ = 0.0;
    settleStarLocked_ = false;
    settleTotalFrames_ = 0;
    settleDroppedFrames_ = 0;
    guideSteps_ = lockUpdates_ = 0;
    lockPosition_.reset();
}

void Phd2ProtocolState::setAppState(const QString& state)
{
    if (!state.isEmpty()) appState_ = state;
}

void Phd2ProtocolState::beginSettleRequest()
{
    settlePhase_ = SettlePhase::Pending;
    lastError_.clear();
    settleDistance_ = 0.0;
    settleElapsedSeconds_ = 0.0;
    settleRequiredSeconds_ = 0.0;
    settleStarLocked_ = false;
    settleTotalFrames_ = 0;
    settleDroppedFrames_ = 0;
}

void Phd2ProtocolState::failSettleRequest(const QString& error)
{
    settlePhase_ = SettlePhase::Failed;
    lastError_ = error;
}

bool Phd2ProtocolState::consumeEvent(const QJsonObject& message)
{
    const auto event = message.value(QStringLiteral("Event")).toString();
    if (event.isEmpty()) return false;
    lastEvent_ = event;
    if (event == "GuideStep") ++guideSteps_;
    if (event == "LockPositionSet" && message.value("X").isDouble() && message.value("Y").isDouble()) {
        lockPosition_ = QPointF(message.value("X").toDouble(), message.value("Y").toDouble());
        ++lockUpdates_;
    } else if (event == "LockPositionLost") {
        lockPosition_.reset();
        ++lockUpdates_;
    }

    if (event == QStringLiteral("AppState")) {
        setAppState(message.value(QStringLiteral("State")).toString());
    } else if (event == QStringLiteral("GuideStep") ||
               event == QStringLiteral("StartGuiding") ||
               event == QStringLiteral("Resumed")) {
        appState_ = QStringLiteral("Guiding");
    } else if (event == QStringLiteral("Paused")) {
        appState_ = QStringLiteral("Paused");
    } else if (event == QStringLiteral("StartCalibration") ||
               event == QStringLiteral("Calibrating")) {
        appState_ = QStringLiteral("Calibrating");
    } else if (event == QStringLiteral("LoopingExposures")) {
        appState_ = QStringLiteral("Looping");
    } else if (event == QStringLiteral("LoopingExposuresStopped") ||
               event == QStringLiteral("GuidingStopped")) {
        appState_ = QStringLiteral("Stopped");
    } else if (event == QStringLiteral("StarSelected")) {
        appState_ = QStringLiteral("Selected");
    } else if (event == QStringLiteral("StarLost") ||
               event == QStringLiteral("LockPositionLost")) {
        appState_ = QStringLiteral("LostLock");
        lastError_ = message.value(QStringLiteral("Status")).toString();
        if (lastError_.isEmpty()) lastError_ = QStringLiteral("Guide star lost");
    } else if (event == QStringLiteral("SettleBegin")) {
        beginSettleRequest();
    } else if (event == QStringLiteral("Settling")) {
        settlePhase_ = SettlePhase::Pending;
        settleDistance_ = message.value(QStringLiteral("Distance")).toDouble();
        settleElapsedSeconds_ = message.value(QStringLiteral("Time")).toDouble();
        settleRequiredSeconds_ = message.value(QStringLiteral("SettleTime")).toDouble();
        settleStarLocked_ = message.value(QStringLiteral("StarLocked")).toBool();
    } else if (event == QStringLiteral("SettleDone")) {
        const int status = message.value(QStringLiteral("Status")).toInt(-1);
        settlePhase_ = status == 0 ? SettlePhase::Succeeded : SettlePhase::Failed;
        lastError_ = message.value(QStringLiteral("Error")).toString();
        settleTotalFrames_ = message.value(QStringLiteral("TotalFrames")).toInt();
        settleDroppedFrames_ = message.value(QStringLiteral("DroppedFrames")).toInt();
    } else if (event == QStringLiteral("CalibrationFailed")) {
        appState_ = QStringLiteral("Stopped");
        lastError_ = message.value(QStringLiteral("Reason")).toString();
        if (settlePhase_ == SettlePhase::Pending) {
            settlePhase_ = SettlePhase::Failed;
        }
    } else if (event == QStringLiteral("Alert")) {
        const auto type = message.value(QStringLiteral("Type")).toString();
        if (type == QStringLiteral("warning") || type == QStringLiteral("error")) {
            lastError_ = message.value(QStringLiteral("Msg")).toString();
        }
    }
    return true;
}

QString Phd2ProtocolState::appState() const { return appState_; }
QString Phd2ProtocolState::lastEvent() const { return lastEvent_; }
QString Phd2ProtocolState::lastError() const { return lastError_; }
Phd2ProtocolState::SettlePhase Phd2ProtocolState::settlePhase() const noexcept
{
    return settlePhase_;
}
double Phd2ProtocolState::settleDistance() const noexcept { return settleDistance_; }
double Phd2ProtocolState::settleElapsedSeconds() const noexcept
{
    return settleElapsedSeconds_;
}
double Phd2ProtocolState::settleRequiredSeconds() const noexcept
{
    return settleRequiredSeconds_;
}
bool Phd2ProtocolState::settleStarLocked() const noexcept { return settleStarLocked_; }
int Phd2ProtocolState::settleTotalFrames() const noexcept { return settleTotalFrames_; }
int Phd2ProtocolState::settleDroppedFrames() const noexcept
{
    return settleDroppedFrames_;
}

} // namespace planetcapture::ui
