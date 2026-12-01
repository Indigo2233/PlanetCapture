#pragma once

#include "planetcapture/processing/plate_solver.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QComboBox;
class QDateTime;
class QLabel;
class QMdiArea;
class QPushButton;

namespace planetcapture::ui {

class MultiCameraWorkspace final : public QWidget {
public:
    using CapturePathResolver = std::function<QString(
        const QString& rootDirectory, const QString& cameraName,
        const QString& sessionTag, int formatIndex,
        const QDateTime& localTime)>;
    struct MainCameraField {
        QString cameraName;
        PlateSolveResult solution;
        std::uint32_t widthPixels{};
        std::uint32_t heightPixels{};
    };
    using MainCameraFieldProvider =
        std::function<std::optional<MainCameraField>()>;

    explicit MultiCameraWorkspace(QWidget* parent = nullptr);

    [[nodiscard]] QJsonArray diagnostics() const;
    [[nodiscard]] QJsonArray automationActions() const;
    void runAutomationAction(const QString& action, const QJsonObject& parameters,
                             std::function<void(bool, const QString&)> completion);
    [[nodiscard]] int sessionCount() const noexcept;
    [[nodiscard]] QStringList availableCameraLabels() const;
    [[nodiscard]] QStringList connectedCameraLabels() const;
    void disconnectCameras();
    QWidget* createConsoleCameraPanel(int deviceIndex, QWidget* parent,
                                      QString* displayName = nullptr,
                                      QString* deviceKey = nullptr,
                                      bool rememberOnFirstSuccess = true);
    [[nodiscard]] QWidget* previewPanelFor(QWidget* consolePanel) const;
    [[nodiscard]] bool consoleCameraBusy(QWidget* consolePanel) const;
    // Disconnect idle capture, stop callbacks and forget exactly this instance.
    // Caller owns removing its parameter section and separate preview dock.
    bool prepareConsoleCameraRemoval(QWidget* consolePanel, QString* error = nullptr);
    void refreshDeviceList();
    void addSimulatorCopies(int count);
    [[nodiscard]] int rememberedCameraCount() const;
    [[nodiscard]] QStringList rememberedCameraKeys() const;
    void setRememberedCameraKeys(const QStringList& keys);
    [[nodiscard]] int cameraIndexForConnectionKey(const QString& key) const;
    int connectRememberedCameras();
    bool addPlaybackFile(const QString& path, QString* error = nullptr,
                         bool rememberOnFirstSuccess = true);
    bool startSynchronizedRecording(const QString& outputDirectory,
                                    int formatIndex, QString* error = nullptr);
    [[nodiscard]] QJsonObject stopSynchronizedRecording();
    [[nodiscard]] bool recordingsFinalizing() const;
    void setCapturePathResolver(CapturePathResolver resolver);
    void setMainCameraFieldProvider(MainCameraFieldProvider provider);
    void setCameraStateChangedHandler(std::function<void()> handler);

private:
    struct DeviceEntry {
        QString driver;
        std::string id;
        QString name;
    };

    void refreshDevices();
    void addSelectedCamera();
    void addSimulatorCopy();
    void choosePlaybackFile();
    void addCamera(const DeviceEntry& entry, bool allowDuplicate,
                   bool rememberOnFirstSuccess = true);
    void updateSummary();
    void toggleSynchronizedRecording();

    QComboBox* selector_{};
    QLabel* summary_{};
    QPushButton* syncRecordButton_{};
    QMdiArea* area_{};
    std::vector<DeviceEntry> devices_;
    std::vector<QPointer<QWidget>> consolePanels_;
    std::uint64_t nextSessionNumber_{1};
    bool synchronizedRecording_{};
    QString synchronizedRunId_;
    CapturePathResolver capturePathResolver_;
    MainCameraFieldProvider mainCameraFieldProvider_;
    std::function<void()> cameraStateChangedHandler_;
};

} // namespace planetcapture::ui
