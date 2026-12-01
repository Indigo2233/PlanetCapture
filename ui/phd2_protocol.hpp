#pragma once

#include <QJsonObject>
#include <QString>

namespace planetcapture::ui {

class Phd2ProtocolState final {
public:
    enum class SettlePhase {
        Idle,
        Pending,
        Succeeded,
        Failed,
    };

    void reset();
    void setAppState(const QString& state);
    void beginSettleRequest();
    void failSettleRequest(const QString& error);
    bool consumeEvent(const QJsonObject& message);

    [[nodiscard]] QString appState() const;
    [[nodiscard]] QString lastEvent() const;
    [[nodiscard]] QString lastError() const;
    [[nodiscard]] SettlePhase settlePhase() const noexcept;
    [[nodiscard]] double settleDistance() const noexcept;
    [[nodiscard]] double settleElapsedSeconds() const noexcept;
    [[nodiscard]] double settleRequiredSeconds() const noexcept;
    [[nodiscard]] bool settleStarLocked() const noexcept;
    [[nodiscard]] int settleTotalFrames() const noexcept;
    [[nodiscard]] int settleDroppedFrames() const noexcept;

private:
    QString appState_{QStringLiteral("Stopped")};
    QString lastEvent_;
    QString lastError_;
    SettlePhase settlePhase_{SettlePhase::Idle};
    double settleDistance_{};
    double settleElapsedSeconds_{};
    double settleRequiredSeconds_{};
    bool settleStarLocked_{};
    int settleTotalFrames_{};
    int settleDroppedFrames_{};
};

} // namespace planetcapture::ui
