#pragma once

#include "ascom_device_session.hpp"

#include <QHash>
#include <QWidget>
#include "planetcapture/automation/power_telemetry.hpp"

#include <memory>
#include <functional>

class QLabel;
class QGridLayout;
class QPushButton;
class QTimer;
class QVBoxLayout;

namespace planetcapture::ui {

class AscomOperationPanel final : public QWidget {
public:
    explicit AscomOperationPanel(std::shared_ptr<AscomDeviceSession> session,
                                 bool compact = false, QWidget* parent = nullptr);

    [[nodiscard]] std::shared_ptr<AscomDeviceSession> session() const;
    void refreshNow();
    [[nodiscard]] bool automationBusy() const { return controlsBusy_ || mountJogActive_ || session_->busy(); }
    void setMountMotionHandler(std::function<void(bool)> handler);

private:
    QLabel* addStatusRow(QVBoxLayout* layout, const QString& key,
                         const QString& label);
    void buildFilterWheel(QVBoxLayout* layout);
    void buildFocuser(QVBoxLayout* layout);
    void refreshFocuserSteps();
    void jogFocuser(int delta, QPushButton* sourceButton);
    void buildRotator(QVBoxLayout* layout);
    void buildTelescope(QVBoxLayout* layout);
    void buildGuider(QVBoxLayout* layout);
    void buildSwitch(QVBoxLayout* layout);
    void buildCoverCalibrator(QVBoxLayout* layout);
    void buildWeather(QVBoxLayout* layout);
    void buildDome(QVBoxLayout* layout);
    void buildSafety(QVBoxLayout* layout);
    void rebuildSwitchRows(int count);
    void runMethodAsync(const QString& member,
                        const QVariantList& arguments,
                        QPushButton* sourceButton);
    void runMountMoveAsync(int direction, int durationMilliseconds,
                           double degreesPerSecond, QPushButton* sourceButton);
    void finishMountAxisMotion(QPushButton* sourceButton = nullptr,
                               bool alsoAbortSlew = false);
    void requestMountAxisRates();
    void applyMountAxisRates(const MountAxisRateSnapshot& snapshot);
    [[nodiscard]] double supportedMountRate(int axis,
                                            double requestedDegreesPerSecond) const;
    void writeDevicePropertyAsync(const QString& member, const QVariant& value,
                                  QPushButton* sourceButton);
    void refreshAscomAsync();
    void applyAscomSnapshot(const DeviceQuerySnapshot& snapshot);
    bool runMethod(const QString& member, const QVariantList& arguments = {});
    bool writeDeviceProperty(const QString& member, const QVariant& value);
    QVariant readProperty(const QString& member, bool* ok = nullptr);
    void setError(const QString& text);
    void setControlsBusy(bool busy);
    [[nodiscard]] bool isEmergencyStopMember(const QString& member) const;
    [[nodiscard]] bool isEmergencyStopWidget(const QWidget* widget) const;

    std::shared_ptr<AscomDeviceSession> session_;
    QWidget* controls_{};
    QLabel* connectionLabel_{};
    QLabel* errorLabel_{};
    QLabel* powerSummaryLabel_{};
    QLabel* powerHistoryLabel_{};
    QTimer* refreshTimer_{};
    QHash<QString, QLabel*> statusLabels_;
    QGridLayout* switchGrid_{};
    int switchRowCount_{};
    bool compact_{};
    bool refreshing_{};
    quint64 lastRevision_{};
    int refreshLatencyMilliseconds_{};
    QHash<QWidget*, bool> busyControlStates_;
    bool controlsBusy_{};
    quint64 focuserJogGeneration_{};
    QVector<AscomAxisRate> primaryAxisRates_;
    QVector<AscomAxisRate> secondaryAxisRates_;
    QTimer* mountJogTimer_{};
    int activeMountAxis_{-1};
    bool mountRatesRequested_{};
    bool mountJogActive_{};
    std::function<void(bool)> mountMotionHandler_;
    PowerTelemetryHistory powerHistory_{240};
};

} // namespace planetcapture::ui
