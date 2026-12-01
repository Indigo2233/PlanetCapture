#pragma once

#include "planetcapture/core/camera_types.hpp"
#include "planetcapture/core/scientific_tools.hpp"
#include "planetcapture/processing/plate_solver.hpp"
#include "preview_export.hpp"

#include <QImage>
#include <QPoint>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

class QContextMenuEvent;
class QMouseEvent;
class QWheelEvent;
class QPainter;

namespace planetcapture::ui {

struct SolarFeatureMarker {
    QString label;
    double latitudeDegrees{};
    double longitudeDegrees{};
    bool flare{};
};

struct SolarCalibrationMatch {
    QPointF localNormalized;
    QPointF referenceMappedNormalized;
    QString label;
    bool prominence{};
};

struct SolarOverlayState {
    bool enabled{};
    bool showGrid{true};
    bool showRotationAxis{true};
    bool showCoordinateLabels{true};
    bool showActiveRegions{true};
    bool showFlares{true};
    bool showRealtimeBrightRegion{true};
    bool showProminences{true};
    bool showProminenceEruptions{true};
    bool showCalibrationMatches{true};
    bool goesThresholdExceeded{};
    QString goesFluxClass;
    double goesFluxWattsPerSquareMeter{};
    double realtimeBrightSigma{3.0};
    double prominenceSigma{3.5};
    double prominenceEruptionGrowthPercent{35.0};
    double northClockwiseDegrees{};
    bool mirrorEast{};
    double observerLatitudeB0Degrees{};
    double centralMeridianL0Degrees{};
    QImage referenceDiskImage;
    QPointF referenceSolarCenterPixels;
    double referenceSolarRadiusPixels{};
    bool referenceSolarGeometryDetected{};
    QString referenceLabel;
    bool referenceOverlayEnabled{};
    double referenceOpacity{0.35};
    bool referenceRegistrationValid{};
    double referenceToLocalClockwiseDegrees{};
    double referenceSourceNorthClockwiseDegrees{};
    bool referenceRegistrationMirrored{};
    std::vector<SolarFeatureMarker> features;
    std::vector<SolarCalibrationMatch> calibrationMatches;
};

struct CelestialAnnotation {
    QString name;
    QString kind;
    double rightAscensionHours{};
    double declinationDegrees{};
    double magnitude{};
};

struct CelestialOverlayState {
    bool enabled{};
    bool showTargetNavigator{true};
    bool showCatalogStars{true};
    bool showNames{true};
    bool showMagnitudes{true};
    bool showDeepSky{true};
    bool showCoordinateGrid{true};
    bool showSolarSystemGeometry{true};
    bool showPlanetAxis{true};
    bool showInnerPlanetPhase{true};
    bool showMarsFeatures{true};
    bool showJupiterBands{true};
    bool showJupiterRedSpot{true};
    bool showSaturnRings{true};
    bool showIceGiantGrid{true};
    bool showLunarPhase{true};
    bool showLunarGrid{true};
    bool showLunarFeatures{true};
    int lunarFeatureMaximumCount{24};
    double lunarFeatureMinimumDiameterKilometers{40.0};
    bool showSatellites{true};
    double stellarLabelMagnitudeLimit{8.0};
    // Screen-clockwise direction of the selected body's north pole after WCS
    // camera rotation, apparent pole position angle and mirror are combined.
    double bodyNorthClockwiseDegrees{};
    bool bodyMirrored{};
    bool bodyCenteredProjection{};
    QString selectedTargetName;
    bool selectedTargetCoordinatesValid{};
    double selectedTargetRightAscensionHours{};
    double selectedTargetDeclinationDegrees{};
    // The real plate-solved field is deliberately separate from the optional
    // body-centred projection used to register close-up planetary geometry.
    bool fieldSolutionValid{};
    PlateSolveResult fieldSolution;
    PlateSolveResult solution;
    bool showLinkedCameraFootprint{};
    QString linkedCameraName;
    PlateSolveResult linkedCameraSolution;
    std::uint32_t linkedCameraWidthPixels{};
    std::uint32_t linkedCameraHeightPixels{};
    std::vector<CelestialAnnotation> annotations;
};

class PreviewWidget final : public QWidget {
public:
    using RoiSelectionHandler = std::function<void(const QRect&)>;
    using MeasurementHandler = std::function<void(double, double, double)>;
    enum class ReticleMode {
        None,
        Crosshair,
        ConcentricCircles,
        RuleOfThirds,
        SolarLunarGrid,
    };
    enum class ColorMapMode {
        Natural,
        SolarHydrogenAlpha,
        SolarCalcium,
        LunarNeutral,
        Thermal,
        Negative,
    };
    enum class ReferenceOverlayMode {
        Off,
        Ghost,
        Blink,
        Difference,
    };

    explicit PreviewWidget(QWidget* parent = nullptr);

    void setFrame(const Frame& frame);
    void setDisplayAdjustment(int blackLevel, int whiteLevel, double gamma);
    void setSharpening(bool enabled, double amount, int radius);
    void setRgbAlignmentEnabled(bool enabled);
    void setStfAdjustment(double shadows, double midtones, double highlights);
    void setToneCurves(const DisplayTone& tone);
    void setColorMapMode(ColorMapMode mode);
    [[nodiscard]] bool freezeReferenceFrame();
    void setReferenceImage(const QImage& image);
    void clearReferenceFrame();
    void setReferenceOverlayMode(ReferenceOverlayMode mode, double opacity);
    void setLunarReferenceOverlay(const QImage& image, bool enabled,
                                  double opacity,
                                  double referenceNorthClockwiseDegrees = 0.0,
                                  double phasePercent = -1.0,
                                  double ageDays = -1.0,
                                  double subEarthLongitudeDegrees = 0.0,
                                  double subEarthLatitudeDegrees = 0.0);
    void setLunarReferenceRegistrationTransform(
        double imageRotationClockwiseDegrees, bool mirrored, bool valid);
    void setFocusPeaking(bool enabled, int threshold);
    void setSaturationOverlayEnabled(bool enabled);
    void setTransientMarker(double x, double y, double significanceSigma,
                            std::uint64_t sequence, bool enabled);
    void setIsophoteOverlay(bool enabled, int levels);
    void setAnalysisOverlay(double centroidX, double centroidY, double diameter, bool valid);
    void setBodyGeometryOverride(double centerX, double centerY,
                                 double diameter, bool valid,
                                 bool forceDiameter = false);
    void setTuningOverlay(const QPointF& diskCenter,
                          const QPointF& brightnessCentroid,
                          double diskRadius, double score,
                          bool valid, bool enabled);
    void setGuidingSearchOverlay(const QRectF& region, const QPointF& feature,
                                 bool featureValid, bool enabled);
    void setReticleMode(ReticleMode mode);
    void setReticleOpacity(double opacity);
    void setStabilizationOffset(const QPointF& imagePixels);
    void setScientificAnnotations(
        bool enabled, QString targetName, double angularDiameterArcseconds,
        double imageScaleArcsecondsPerPixel, double orientationDegrees,
        bool mirrorEast, bool showOutline, bool showCompass, bool showScaleBar,
        bool showPointLabels, std::vector<DetectedPointSource> pointSources);
    void setBodyOutlineSizing(bool useMeasuredOutline,
                              double fixedDiameterPixels);
    void setAdcOverlay(const QPointF& redMinusGreen, const QPointF& blueMinusGreen,
                       bool valid, bool enabled);
    void setSpectrumTraceOverlay(SpectrumAxis axis, std::uint32_t center,
                                 std::uint32_t apertureWidth, bool enabled);
    void setIntensityProfileOverlay(SpectrumAxis axis, std::uint32_t center,
                                    std::uint32_t stripWidth, bool enabled);
    void setSolarOverlay(const SolarOverlayState& state);
    void setCelestialOverlay(const CelestialOverlayState& state);
    void setTargetPresentationSuppressed(bool suppressed);
    void setRoiSelectionEnabled(bool enabled);
    void setRoiSelectionHandler(RoiSelectionHandler handler);
    void setMeasurementMode(bool enabled, double imageScaleArcsecondsPerPixel,
                            double orientationDegrees, bool mirrorEast);
    void setMeasurementHandler(MeasurementHandler handler);
    void clearMeasurement();
    void resetView();
    void setSolarColorization(bool enabled, const std::array<QRgb,256>& lookup);
    void clearFrame();

    [[nodiscard]] double zoomFactor() const noexcept { return zoomFactor_; }
    [[nodiscard]] QPointF viewPanOffset() const noexcept { return panOffset_; }
    [[nodiscard]] bool roiSelectionEnabled() const noexcept { return roiSelectionEnabled_; }
    [[nodiscard]] ReticleMode reticleMode() const noexcept { return reticleMode_; }
    [[nodiscard]] double reticleOpacity() const noexcept { return reticleOpacity_; }
    [[nodiscard]] ColorMapMode colorMapMode() const noexcept { return colorMapMode_; }
    [[nodiscard]] double solarReferenceDisplayRotationDegrees() const noexcept
    {
        return solarOverlay_.northClockwiseDegrees -
               solarOverlay_.referenceSourceNorthClockwiseDegrees;
    }
    [[nodiscard]] bool solarReferenceDisplayMirrored() const noexcept
    {
        return solarOverlay_.mirrorEast;
    }
    [[nodiscard]] bool sharpeningEnabled() const noexcept { return sharpeningEnabled_; }
    [[nodiscard]] double sharpeningAmount() const noexcept { return sharpeningAmount_; }
    [[nodiscard]] int sharpeningRadius() const noexcept { return sharpeningRadius_; }
    [[nodiscard]] bool rgbAlignmentEnabled() const noexcept {
        return rgbAlignmentEnabled_;
    }
    [[nodiscard]] QPointF rgbRedMinusGreenOffset() const noexcept {
        return rgbRedMinusGreenOffset_;
    }
    [[nodiscard]] QPointF rgbBlueMinusGreenOffset() const noexcept {
        return rgbBlueMinusGreenOffset_;
    }
    [[nodiscard]] bool measurementMode() const noexcept { return measurementMode_; }
    [[nodiscard]] bool targetPresentationSuppressed() const noexcept {
        return targetPresentationSuppressed_;
    }
    [[nodiscard]] bool hasReferenceFrame() const noexcept {
        return !referenceImage_.isNull();
    }
    [[nodiscard]] ReferenceOverlayMode referenceOverlayMode() const noexcept {
        return referenceOverlayMode_;
    }
    [[nodiscard]] QPointF stabilizationOffset() const noexcept {
        return stabilizationOffsetImage_;
    }
    [[nodiscard]] QImage sourceImageSnapshot() const { return sourceImage_; }
    // Render the processed native pixels, not a resized widget screenshot.
    // Export filtering never changes the on-screen view or its hit targets.
    [[nodiscard]] QImage exportPreview(const PreviewExportOptions& options);
    [[nodiscard]] QImage lunarReferenceImageSnapshot() const {
        return lunarReferenceImage_;
    }
    [[nodiscard]] double lunarReferenceNorthClockwiseDegrees() const noexcept {
        return lunarReferenceNorthClockwiseDegrees_;
    }
    [[nodiscard]] double lunarReferenceDisplayRotationDegrees() const noexcept {
        if (lunarReferenceRegistrationValid_)
            return lunarReferenceRegistrationRotationDegrees_;
        return celestialOverlay_.bodyMirrored
            ? celestialOverlay_.bodyNorthClockwiseDegrees +
                  lunarReferenceNorthClockwiseDegrees_
            : celestialOverlay_.bodyNorthClockwiseDegrees -
                  lunarReferenceNorthClockwiseDegrees_;
    }
    [[nodiscard]] bool lunarReferenceDisplayMirrored() const noexcept {
        return lunarReferenceRegistrationValid_
            ? lunarReferenceRegistrationMirrored_
            : celestialOverlay_.bodyMirrored;
    }
    [[nodiscard]] bool hasDetectedDisk() const noexcept {
        return bodyGeometryOverrideValid_ || hasAnalysisOverlay_;
    }
    [[nodiscard]] QPointF detectedDiskCenter() const noexcept {
        return bodyGeometryOverrideValid_
            ? QPointF(bodyGeometryOverrideX_, bodyGeometryOverrideY_)
            : QPointF(centroidX_, centroidY_);
    }
    [[nodiscard]] double detectedDiskDiameter() const noexcept {
        return bodyGeometryOverrideValid_ ? bodyGeometryOverrideDiameter_ : diameter_;
    }
    [[nodiscard]] bool hasBodyGeometryOverride() const noexcept {
        return bodyGeometryOverrideValid_;
    }
    [[nodiscard]] bool hasRealtimeSolarBrightRegion() const noexcept {
        return realtimeBrightRegion_.has_value();
    }
    [[nodiscard]] std::size_t realtimeSolarProminenceCount() const noexcept {
        return realtimeProminences_.size();
    }

protected:
    void paintEvent(QPaintEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    struct LunarFeatureHitRegion {
        QRectF screenBounds;
        std::size_t catalogIndex{};
    };
    struct RealtimeSolarMarker {
        QPointF normalizedPosition;
        double radiusNormalized{0.035};
        double significanceSigma{};
        double response{};
        double heightNormalized{};
        double angleDegrees{};
        bool eruption{};
        QString label;
    };
    struct ProminenceTrack {
        double angleDegrees{};
        double responseBaseline{};
        double heightBaseline{};
        int samples{};
        std::uint64_t firstSequence{};
        std::uint64_t lastSequence{};
    };

    void rebuildDisplayImage();
    void paintScene(class PreviewScenePainter& painter, const QRectF& viewportRect,
                    const QRectF& target, const PreviewExportOptions& options,
                    bool interactive);
    void rebuildFocusPeakingSamples();
    void rebuildIsophoteSamples();
    void rebuildSolarRealtimeDetections(bool force = false);
    [[nodiscard]] QRectF imageTargetRect() const;
    [[nodiscard]] QPointF widgetToImage(const QPointF& position, bool clamp) const;
    [[nodiscard]] QString pixelDescription(const QPoint& pixel) const;
    void showPixelInspector(const QPointF& widgetPosition, const QPoint& globalPosition);

    QImage sourceImage_;
    QImage image_;
    QImage referenceImage_;
    QImage lunarReferenceImage_;
    std::optional<Frame> latestFrame_;
    std::vector<QPoint> saturatedSamples_;
    std::vector<QPoint> focusPeakingSamples_;
    std::vector<std::vector<QPoint>> isophoteSamples_;
    int saturationSampleStride_{1};
    std::uint64_t sequence_{};
    double centroidX_{};
    double centroidY_{};
    double diameter_{};
    bool hasAnalysisOverlay_{false};
    double bodyGeometryOverrideX_{};
    double bodyGeometryOverrideY_{};
    double bodyGeometryOverrideDiameter_{};
    bool bodyGeometryOverrideValid_{false};
    bool bodyGeometryOverrideForceDiameter_{false};
    QPointF tuningDiskCenter_;
    QPointF tuningBrightnessCentroid_;
    double tuningDiskRadius_{};
    double tuningScore_{};
    bool tuningOverlayValid_{false};
    bool tuningOverlayEnabled_{false};
    QRectF guidingSearchRegion_;
    QPointF guidingFeaturePosition_;
    bool guidingFeatureValid_{false};
    bool guidingSearchOverlayEnabled_{false};
    ReticleMode reticleMode_{ReticleMode::ConcentricCircles};
    double reticleOpacity_{0.6};
    QPointF stabilizationOffsetImage_;
    bool scientificAnnotationsEnabled_{false};
    QString scientificTargetName_;
    double scientificAngularDiameterArcseconds_{};
    double scientificImageScaleArcsecondsPerPixel_{};
    double scientificOrientationDegrees_{};
    bool scientificMirrorEast_{false};
    bool scientificShowOutline_{true};
    bool scientificShowCompass_{true};
    bool scientificShowScaleBar_{true};
    bool scientificShowPointLabels_{true};
    bool useMeasuredBodyOutline_{true};
    double fixedBodyDiameterPixels_{};
    std::vector<DetectedPointSource> scientificPointSources_;
    QPointF adcRedMinusGreen_;
    QPointF adcBlueMinusGreen_;
    bool adcOverlayValid_{false};
    bool adcOverlayEnabled_{false};
    SpectrumAxis spectrumTraceAxis_{SpectrumAxis::Horizontal};
    std::uint32_t spectrumTraceCenter_{};
    std::uint32_t spectrumTraceApertureWidth_{15};
    bool spectrumTraceEnabled_{false};
    SpectrumAxis intensityProfileAxis_{SpectrumAxis::Horizontal};
    std::uint32_t intensityProfileCenter_{};
    std::uint32_t intensityProfileWidth_{5};
    bool intensityProfileOverlayEnabled_{false};
    SolarOverlayState solarOverlay_;
    CelestialOverlayState celestialOverlay_;
    bool targetPresentationSuppressed_{false};
    std::optional<RealtimeSolarMarker> realtimeBrightRegion_;
    std::vector<RealtimeSolarMarker> realtimeProminences_;
    std::vector<ProminenceTrack> prominenceTracks_;
    std::uint64_t lastRealtimeSolarSequence_{};
    QPointF lastRealtimeSolarCenter_;
    double lastRealtimeSolarRadius_{};
    int blackLevel_{0};
    int whiteLevel_{255};
    double gamma_{1.0};
    bool sharpeningEnabled_{false};
    double sharpeningAmount_{0.75};
    int sharpeningRadius_{1};
    bool rgbAlignmentEnabled_{false};
    QPointF rgbRedMinusGreenOffset_;
    QPointF rgbBlueMinusGreenOffset_;
    std::uint64_t rgbAlignmentFrameCounter_{};
    double stfShadows_{0.0};
    double stfMidtones_{0.5};
    double stfHighlights_{1.0};
    DisplayTone toneCurves_;
    ColorMapMode colorMapMode_{ColorMapMode::Natural};
    ReferenceOverlayMode referenceOverlayMode_{ReferenceOverlayMode::Off};
    double referenceOverlayOpacity_{0.35};
    bool lunarReferenceOverlayEnabled_{};
    double lunarReferenceOverlayOpacity_{0.38};
    double lunarReferenceNorthClockwiseDegrees_{};
    bool lunarReferenceRegistrationValid_{};
    double lunarReferenceRegistrationRotationDegrees_{};
    bool lunarReferenceRegistrationMirrored_{};
    double lunarReferencePhasePercent_{-1.0};
    double lunarReferenceAgeDays_{-1.0};
    double lunarSubEarthLongitudeDegrees_{};
    double lunarSubEarthLatitudeDegrees_{};
    std::vector<LunarFeatureHitRegion> lunarFeatureHitRegions_;
    std::optional<std::size_t> selectedLunarFeatureIndex_;
    bool focusPeakingEnabled_{false};
    int focusPeakingThreshold_{45};
    bool saturationOverlayEnabled_{false};
    bool isophoteOverlayEnabled_{false};
    int isophoteLevels_{4};
    bool transientMarkerEnabled_{false};
    double transientMarkerX_{};
    double transientMarkerY_{};
    double transientMarkerSignificance_{};
    std::uint64_t transientMarkerSequence_{};
    double zoomFactor_{1.0};
    bool solarColorEnabled_{};
    std::array<QRgb,256> solarColorLookup_{};
    QPointF panOffset_;
    QPointF lastMousePosition_;
    QPointF selectionStart_;
    QPointF selectionCurrent_;
    bool panning_{false};
    bool selectingRoi_{false};
    bool roiSelectionEnabled_{false};
    RoiSelectionHandler roiSelectionHandler_;
    QPointF measurementStart_;
    QPointF measurementEnd_;
    bool measurementMode_{false};
    bool measuring_{false};
    bool measurementValid_{false};
    double measurementImageScale_{};
    double measurementOrientation_{};
    bool measurementMirrorEast_{false};
    MeasurementHandler measurementHandler_;
};

} // namespace planetcapture::ui
