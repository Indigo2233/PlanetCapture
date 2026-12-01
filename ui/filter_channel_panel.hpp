#pragma once
#include "ascom_device_session.hpp"
#include "planetcapture/core/camera_driver.hpp"
#include <QJsonObject>
#include <QWidget>
#include <functional>

class QTableWidget;
class QLabel;
class QComboBox;

namespace planetcapture::ui {
class FilterChannelPanel final : public QWidget {
public:
    using Completion = std::function<void(bool, const QString&)>;
    explicit FilterChannelPanel(QWidget* parent = nullptr);
    void setCamera(ICameraDriver* camera, QString key);
    void setApplyHandler(std::function<CameraSettings(const CameraSettings&)> handler);
    void setApplyAllowed(std::function<bool()> handler);
    void setDeviceProviders(std::function<std::shared_ptr<AscomDeviceSession>()> wheel,
        std::function<QHash<int, std::shared_ptr<AscomDeviceSession>>()> focusers);
    void setChannelChangedHandler(std::function<void(const QString&, const QStringList&)> handler);
    void activateChannel(const QString& name, Completion completion = {});
    void selectChannel(const QString& name, Completion completion = {});
    void rememberCurrent();
    [[nodiscard]] QStringList filterNames() const { return filterNames_; }
    [[nodiscard]] bool applying() const { return applying_; }
    [[nodiscard]] QJsonObject channelProfile(const QString& name) const;
private:
    QJsonObject snapshot() const;
    void save();
    void rebuildTable();
    void edited(int row, int column);
    void editSdkControls();
    void pollDevices();
    void finishApply(bool success, const QString& error, Completion completion);
    void applyChannel(const QString& name, Completion completion);
    ICameraDriver* camera_{};
    QString cameraKey_, currentChannel_{QStringLiteral("当前滤镜")};
    QJsonObject profiles_;
    QStringList filterNames_;
    QTableWidget* table_{};
    QComboBox* focuser_{};
    QLabel* status_{};
    bool rebuilding_{}, applying_{}, polling_{}, focusPolling_{}, currentApplied_{}, pendingApply_{};
    quint64 generation_{};
    std::function<CameraSettings(const CameraSettings&)> apply_;
    std::function<bool()> allowed_;
    std::function<std::shared_ptr<AscomDeviceSession>()> wheel_;
    std::function<QHash<int, std::shared_ptr<AscomDeviceSession>>()> focusers_;
    std::function<void(const QString&, const QStringList&)> channelChanged_;
};
}
