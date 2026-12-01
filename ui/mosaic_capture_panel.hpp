#pragma once

#include "planetcapture/processing/mosaic_planner.hpp"

#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;

namespace planetcapture::ui {

class MosaicCoverageWidget final : public QWidget {
public:
    struct CapturedTile {
        MosaicTile tile;
        QImage image;
        QPointF registrationResidualPixels;
        double registrationScore{};
    };

    explicit MosaicCoverageWidget(QWidget* parent = nullptr);
    void setPlan(std::vector<MosaicTile> tiles, double targetWidth,
                 double targetHeight, double fieldWidth, double fieldHeight);
    void setLunarPhaseMask(bool enabled, double illuminatedFraction,
                           double brightLimbAngleDegrees);
    void setReferenceImage(const QImage& image, const QRectF& sourceRect = {});
    void clearCaptured();
    void shiftCaptured(double xDegrees, double yDegrees);
    void rescaleCapturedAroundTarget(double xScale, double yScale);
    [[nodiscard]] CapturedTile addCaptured(const MosaicTile& tile,
                                           const QImage& image,
                                           bool featureAlign);
    void setCurrentIndex(int index);
    [[nodiscard]] const std::vector<CapturedTile>& capturedTiles() const noexcept;
    [[nodiscard]] QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    [[nodiscard]] QPointF estimateResidual(const MosaicTile& tile,
                                           const QImage& image,
                                           double* score) const;
    [[nodiscard]] QRectF tileRect(const MosaicTile& tile) const;
    [[nodiscard]] QRectF targetRect() const;

    std::vector<MosaicTile> tiles_;
    std::vector<CapturedTile> captured_;
    double targetWidth_{0.55};
    double targetHeight_{0.55};
    double fieldWidth_{0.25};
    double fieldHeight_{0.18};
    bool lunarPhaseMaskEnabled_{};
    double lunarIlluminatedFraction_{1.0};
    double lunarBrightLimbAngleDegrees_{};
    QImage referenceImage_;
    QRectF referenceSourceRect_;
    int currentIndex_{-1};
};

class MosaicCapturePanel final : public QWidget {
public:
    using Completion = std::function<void(bool, const QString&)>;
    struct ObjectGeometry {
        bool detected{};
        bool clipped{};
        bool limbFitReliable{};
        QPointF centerPixels;
        double diameterPixels{};
        QSize frameSize;
        bool orientationReliable{};
        double northClockwiseDegrees{};
        bool mirrored{};
    };
    struct Hooks {
        std::function<void(Completion)> begin;
        // Absolute east/north offset from the mount position captured by begin().
        // The panel measures how those two sky axes appear on the current camera
        // instead of trusting a possibly stale rotation/mirror setting.
        std::function<void(double, double, Completion)> moveToSkyOffset;
        std::function<void(int, double, double, Completion)> moveToOffset;
        std::function<void(int, int, Completion)> captureFrames;
        std::function<QImage()> previewSnapshot;
        std::function<void()> restoreCenter;
        std::function<void()> stopMotion;
        std::function<std::optional<QSizeF>()> currentFieldOfView;
        std::function<QString()> currentFieldOfViewSource;
        std::function<std::optional<ObjectGeometry>()> currentObjectGeometry;
        std::function<void()> refineObjectGeometry;
    };

    explicit MosaicCapturePanel(Hooks hooks, QWidget* parent = nullptr);
    void refreshAutomaticFieldOfView();
    [[nodiscard]] bool isRunning() const noexcept { return running_; }
    [[nodiscard]] bool fastAxisMotionEnabled() const;

private:
    void rebuildPlan(bool allowWhileRunning = false);
    void adoptVerifiedFieldOfView();
    void tryAnchorFromCurrentFrame();
    void toggleRun();
    void calibrateMountAxes(std::function<void(bool, const QString&)> completion);
    void runNextTile();
    void verifyAndCaptureCurrentTile();
    [[nodiscard]] std::size_t chooseNextMissingTile() const;
    void updateCoveredTiles(const MosaicTile& actualTile);
    void finishRun(const QString& message, bool error = false);
    void recordManualTile();
    void useCurrentFrameAsReference();
    [[nodiscard]] QPointF offsetFor(const MosaicTile& tile) const;
    [[nodiscard]] QPointF skyOffsetForSensorOffset(const QPointF& sensorOffset) const;
    void boundCurrentSkyStep(double maximumAxisDegrees);

    Hooks hooks_;
    MosaicCoverageWidget* coverage_{};
    QComboBox* target_{};
    QDoubleSpinBox* targetWidth_{};
    QDoubleSpinBox* targetHeight_{};
    QDoubleSpinBox* fieldWidth_{};
    QDoubleSpinBox* fieldHeight_{};
    QDoubleSpinBox* overlap_{};
    QSpinBox* framesPerTile_{};
    QDoubleSpinBox* settlingSeconds_{};
    QDoubleSpinBox* maximumStepFraction_{};
    QCheckBox* lunarPhasePlanning_{};
    QDoubleSpinBox* lunarIllumination_{};
    QDoubleSpinBox* lunarBrightLimbAngle_{};
    QWidget* lunarPhaseControls_{};
    QCheckBox* featureAlignment_{};
    QCheckBox* calibrateAxes_{};
    QCheckBox* fastAxisMotion_{};
    QCheckBox* restoreCenter_{};
    QPushButton* runButton_{};
    QPushButton* pauseButton_{};
    QPushButton* stopButton_{};
    QLabel* status_{};
    std::vector<MosaicTile> tiles_;
    std::vector<bool> coveredTiles_;
    std::size_t nextTile_{};
    std::size_t currentTileIndex_{};
    QPointF bodyCenterFromAnchorDegrees_;
    QPointF lastActualSensorOffsetDegrees_;
    QPointF currentCommandedSensorOffsetDegrees_;
    QPointF pendingActualSensorOffsetDegrees_;
    QPointF currentRequestedSkyOffsetDegrees_;
    QImage anchorImage_;
    QImage previousRegistrationImage_;
    QImage pendingRegistrationImage_;
    QImage manualPreviousImage_;
    QPointF manualSensorOffsetDegrees_;
    int manualTileCount_{};
    double pendingRegistrationScore_{};
    // Camera-centre sensor displacement = matrix * east/north sky displacement.
    double skyToSensorXX_{1.0};
    double skyToSensorXY_{};
    double skyToSensorYX_{};
    double skyToSensorYY_{1.0};
    bool axesCalibrated_{};
    bool transitStep_{};
    bool approachingTile_{};
    bool provisionalBodyCenter_{};
    bool manualCenterProvisional_{};
    QPointF provisionalInteriorDirection_;
    int provisionalExplorationSteps_{};
    int stationaryMoveCount_{};
    bool running_{};
    bool paused_{};
};

} // namespace planetcapture::ui
