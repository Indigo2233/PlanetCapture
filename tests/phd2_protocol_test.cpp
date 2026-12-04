#include "phd2_protocol.hpp"

#include <QCoreApplication>
#include <QJsonObject>

#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    using State = planetcapture::ui::Phd2ProtocolState;
    try {
        State state;
        require(state.consumeEvent(QJsonObject{{"Event", "AppState"},
                                               {"State", "Guiding"}}),
                "AppState event was not consumed");
        require(state.appState() == QStringLiteral("Guiding"),
                "AppState was not applied");

        state.consumeEvent(QJsonObject{{"Event", "StarLost"},
                                       {"Status", "low SNR"}});
        require(state.appState() == QStringLiteral("LostLock") &&
                    state.lastError() == QStringLiteral("low SNR"),
                "StarLost state was not applied");
        state.consumeEvent(QJsonObject{{"Event", "GuideStep"}});
        state.consumeEvent(QJsonObject{{"Event", "LockPositionSet"}, {"X", 123.5}, {"Y", 42.75}});
        require(state.guideSteps() == 1 && state.lockPosition() == QPointF(123.5,42.75) &&
                state.lockUpdates() == 1, "PHD2 drift clock and fractional lock coordinates");
        require(state.appState() == QStringLiteral("Guiding"),
                "GuideStep did not restore Guiding state");

        state.beginSettleRequest();
        require(state.settlePhase() == State::SettlePhase::Pending,
                "settle request did not become pending");
        state.consumeEvent(QJsonObject{{"Event", "Settling"},
                                       {"Distance", 0.72},
                                       {"Time", 4.0},
                                       {"SettleTime", 8.0},
                                       {"StarLocked", true}});
        require(state.settlePhase() == State::SettlePhase::Pending &&
                    state.settleDistance() == 0.72 &&
                    state.settleElapsedSeconds() == 4.0 &&
                    state.settleRequiredSeconds() == 8.0 &&
                    state.settleStarLocked(),
                "Settling progress was not captured");
        state.consumeEvent(QJsonObject{{"Event", "SettleDone"},
                                       {"Status", 0},
                                       {"Error", ""},
                                       {"TotalFrames", 7},
                                       {"DroppedFrames", 1}});
        require(state.settlePhase() == State::SettlePhase::Succeeded &&
                    state.settleTotalFrames() == 7 &&
                    state.settleDroppedFrames() == 1,
                "successful SettleDone was not captured");

        state.beginSettleRequest();
        state.consumeEvent(QJsonObject{{"Event", "SettleDone"},
                                       {"Status", 1},
                                       {"Error", "timed-out"}});
        require(state.settlePhase() == State::SettlePhase::Failed &&
                    state.lastError() == QStringLiteral("timed-out"),
                "failed SettleDone was not captured");
        state.consumeEvent(QJsonObject{{"Event", "Paused"}});
        require(state.appState() == QStringLiteral("Paused"),
                "Paused state was not applied");
        require(!state.consumeEvent(QJsonObject{{"result", "Stopped"}, {"id", 1}}),
                "RPC response was incorrectly treated as an event");
        std::cout << "[PASS] PHD2 protocol state\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "[FAIL] PHD2 protocol state: " << exception.what() << '\n';
        return 1;
    }
}
