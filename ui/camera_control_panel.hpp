#pragma once

#include "planetcapture/core/camera_driver.hpp"

#include <QRect>
#include <QJsonArray>
#include <QJsonObject>
#include <QWidget>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QSlider;
class QSpinBox;
class QTimer;
class QVBoxLayout;

namespace planetcapture::ui {
class RoiOverview;

struct CameraPanelRuntimeStatus {
    std::uint64_t diskAvailableBytes{};
    std::size_t bufferAvailableFrames{};
    std::size_t bufferCapacityFrames{};
    double cameraFramesPerSecond{};
    double recordingFramesPerSecond{};
    std::uint64_t recordedFrames{};
    std::uint64_t droppedFrames{};
    bool connected{false};
    bool recording{false};
};

class CameraControlPanel final : public QWidget {
public:
    using AppliedHandler = std::function<void(
        const CameraControlDescriptor&, const CameraControlValue&)>;
    using ImageSettingsHandler =
        std::function<CameraSettings(const CameraSettings&)>;
    using RoiSelectionHandler = std::function<void(bool)>;
    using ErrorHandler = std::function<void(const QString&)>;

    explicit CameraControlPanel(QWidget* parent = nullptr);

    void setPersistenceKey(QString connectionKey);
    void setCamera(ICameraDriver* camera, const QString& displayName);
    void clearCamera();
    void setEditingEnabled(bool enabled);
    void setImageEditingEnabled(bool enabled);
    void setRuntimeStatus(const CameraPanelRuntimeStatus& status);
    void refreshValues();
    [[nodiscard]] QJsonArray automationActions() const;
    std::pair<bool, QString> runAutomationAction(const QString& action, const QJsonObject& parameters);
    void setAppliedHandler(AppliedHandler handler);
    void setImageSettingsHandler(ImageSettingsHandler handler);
    void setRoiSelectionHandler(RoiSelectionHandler handler);
    void setErrorHandler(ErrorHandler handler);
    void applyPreviewRoi(const QRect& frameSelection,
                         const QSize& sourceFrameSize = {});

    [[nodiscard]] QSize minimumSizeHint() const override { return {0, 0}; }

private:
    struct ControlRow {
        CameraControlDescriptor descriptor;
        QWidget* widget{};
        QCheckBox* automatic{};
        QSlider* slider{};
        QDoubleSpinBox* value{};
        QPushButton* action{};
    };

    void rebuildRows();
    void applyRow(ControlRow& row, std::int64_t rawValue, bool automatic);
    void updateRow(ControlRow& row, const CameraControlValue& value);
    void updateRowAvailability(ControlRow& row);
    void updateImageRanges();
    void updateImageControls(const CameraSettings& settings);
    void applyImageSettings();
    void updateImageSummary();
    void moveAppliedRoi(QPoint origin);
    void updateExposureRange();
    void restorePersistedControls();

    ICameraDriver* camera_{};
    QString cameraDisplayName_;
    QString persistenceKey_;
    std::vector<CameraControlDescriptor> descriptors_;
    std::vector<ControlRow> rows_;
    AppliedHandler appliedHandler_;
    ImageSettingsHandler imageSettingsHandler_;
    RoiSelectionHandler roiSelectionHandler_;
    ErrorHandler errorHandler_;
    bool editingEnabled_{false};
    bool imageEditingEnabled_{false};
    bool showAll_{false};

    QLabel* cameraNameLabel_{};
    QComboBox* imageFormatControl_{};
    QComboBox* imageBinningControl_{};
    QSpinBox* roiXControl_{};
    QSpinBox* roiYControl_{};
    QSpinBox* roiWidthControl_{};
    QSpinBox* roiHeightControl_{};
    RoiOverview* roiOverview_{};
    QDoubleSpinBox* imageFrameRateControl_{};
    QPushButton* fullFrameButton_{};
    QPushButton* drawRoiButton_{};
    QPushButton* applyImageButton_{};
    QLabel* diskStatusLabel_{};
    QProgressBar* bufferStatusBar_{};
    QLabel* bufferStatusLabel_{};
    QLabel* fpsStatusLabel_{};
    QLabel* droppedStatusLabel_{};
    QLabel* sdkSyncLabel_{};
    QWidget* rowsHost_{};
    QVBoxLayout* rowsLayout_{};
    QPushButton* moreButton_{};
    QPushButton* exposureRangeButton_{};
    QTimer* refreshTimer_{};
    int exposureRangeIndex_{};
};

} // namespace planetcapture::ui
