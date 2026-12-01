#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <cstdint>
#include <cstddef>
#include <span>
#include <vector>

namespace planetcapture {

enum class SpectrumAxis {
    Horizontal,
    Vertical,
};

struct SpectrumExtractionSettings {
    SpectrumAxis axis{SpectrumAxis::Horizontal};
    std::uint32_t traceCenter{}; // Zero selects the frame centre.
    std::uint32_t apertureWidth{15};
    std::uint32_t backgroundGap{5};
    std::uint32_t backgroundWidth{10};
    std::uint32_t smoothingRadius{2};
    bool subtractBackground{true};
    double calibrationPixel0{0.0};
    double calibrationWavelength0Nanometers{400.0};
    double calibrationPixel1{639.0};
    double calibrationWavelength1Nanometers{700.0};
    double peakSigma{2.5};
    std::uint32_t maximumPeaks{12};
};

struct SpectrumPeak {
    std::uint32_t pixel{};
    double wavelengthNanometers{};
    double intensity{};
    double signalToNoise{};
};

struct SpectrumProfile {
    std::uint64_t sequence{};
    SpectrumAxis axis{SpectrumAxis::Horizontal};
    std::vector<double> wavelengthsNanometers;
    std::vector<double> intensity;
    std::vector<double> background;
    std::vector<SpectrumPeak> peaks;
    double minimum{};
    double maximum{};
    double integratedFlux{};
};

[[nodiscard]] SpectrumProfile extractSpectrum(
    const Frame& frame,
    const SpectrumExtractionSettings& settings = {});

class SpectrumAccumulator {
public:
    void reset() noexcept;
    [[nodiscard]] SpectrumProfile add(const SpectrumProfile& profile);
    [[nodiscard]] std::uint64_t count() const noexcept { return count_; }

private:
    std::uint64_t count_{};
    SpectrumProfile average_;
};

struct PointSourceSettings {
    double thresholdSigma{4.0};
    std::uint32_t maximumSources{30};
    double minimumSeparationPixels{10.0};
};

struct DetectedPointSource {
    double x{};
    double y{};
    double peak{};
    double integratedBrightness{};
    double fwhmPixels{};
    double signalToNoise{};
};

[[nodiscard]] std::vector<DetectedPointSource> detectPointSources(
    const Frame& frame,
    const PointSourceSettings& settings = {});

struct ObjectGeometryCalculation {
    double diameterPixels{};
    double angularDiameterArcseconds{};
    double imageScaleArcsecondsPerPixel{};
    double focalLengthMillimeters{};
    double focalRatio{};
    double fieldWidthArcminutes{};
    double fieldHeightArcminutes{};
    double onePixelRelativeUncertaintyPercent{};
};

[[nodiscard]] ObjectGeometryCalculation calculateObjectGeometry(
    double diameterPixels,
    double angularDiameterArcseconds,
    double pixelSizeMicrometers,
    double apertureMillimeters,
    std::uint32_t frameWidth,
    std::uint32_t frameHeight);

struct AtmosphericDispersionCalculation {
    double altitudeDegrees{};
    double zenithDistanceDegrees{};
    double refractivityBluePartsPerMillion{};
    double refractivityRedPartsPerMillion{};
    double differentialRefractionArcseconds{};
    double differentialRefractionPixels{};
};

struct IntensityProfileSettings {
    SpectrumAxis axis{SpectrumAxis::Horizontal};
    std::uint32_t center{}; // Zero selects the frame centre.
    std::uint32_t stripWidth{3};
    std::uint32_t smoothingRadius{1};
};

struct IntensityProfile {
    std::uint64_t sequence{};
    SpectrumAxis axis{SpectrumAxis::Horizontal};
    std::vector<double> positionsPixels;
    std::vector<double> intensity;
    double minimum{};
    double maximum{};
    double mean{};
    double peakPositionPixels{};
};

[[nodiscard]] IntensityProfile extractIntensityProfile(
    const Frame& frame,
    const IntensityProfileSettings& settings = {});

struct DiskRadialProfile {
    std::uint64_t sequence{};
    std::vector<double> normalizedRadius;
    std::vector<double> intensity;
    double centerMean{};
    double midDiskMean{};
    double limbMean{};
    double outsideMean{};
    double limbContrast{};
    double strongestEdgeRadius{};
    double limbAzimuthalNonUniformityPercent{};
    bool valid{false};
};

[[nodiscard]] DiskRadialProfile analyzeDiskRadialProfile(
    const Frame& frame,
    double centerX,
    double centerY,
    double radiusPixels,
    std::uint32_t radialBins = 64);

struct AnnularSymmetryMeasurement {
    std::uint64_t sequence{};
    double backgroundMean{};
    double photocenterX{};
    double photocenterY{};
    double offsetX{};
    double offsetY{};
    double offsetPixels{};
    double offsetPercentRadius{};
    double annularSignalMean{};
    double annularNonUniformityPercent{};
    bool valid{false};
};

struct LunarOrientationResult {
    bool valid{false};
    double northClockwiseDegrees{};
    bool mirrored{};
    double score{};
    double confidence{};
    std::uint32_t matchedFeatures{};
    double visibleFraction{};
    bool partialFrame{};
};

// Estimates the screen-clockwise direction of lunar north by matching the
// contrast pattern of major maria and bright landmarks inside a detected
// lunar limb.  Visible landmarks are selected independently, so a reliable
// fitted limb may be partly outside the ROI. It is intended for close-up lunar
// frames that cannot be plate solved. Mirror state is supplied manually so
// image texture cannot silently flip the camera geometry.
[[nodiscard]] LunarOrientationResult estimateLunarOrientation(
    const Frame& frame,
    double centerX,
    double centerY,
    double radiusPixels,
    bool mirrored);

// Position angle of an object's north pole measured eastward from celestial
// north.  Target right ascension is in hours; pole right ascension is degrees.
// This combines with a WCS camera rotation to orient body-fixed grids.
[[nodiscard]] double celestialPolePositionAngleDegrees(
    double targetRightAscensionHours,
    double targetDeclinationDegrees,
    double poleRightAscensionDegrees,
    double poleDeclinationDegrees);

// Measures the symmetry of an out-of-focus stellar ring or a planetary limb.
// The result is a diagnostic aid only: seeing, surface detail and clipping can
// mimic collimation error and must be distinguished by the observer.
[[nodiscard]] AnnularSymmetryMeasurement analyzeAnnularSymmetry(
    const Frame& frame,
    double centerX,
    double centerY,
    double radiusPixels,
    double innerRadiusFraction = 0.45,
    double outerRadiusFraction = 0.95);

struct SensorCharacterization {
    double systemGainElectronsPerAdu{};
    double readNoiseElectrons{};
    double estimatedFullWellElectrons{};
    double dynamicRangeStops{};
    double usableLevels{};
};

// Photon-transfer estimate from a pair of bias/dark frames and a pair of
// uniformly illuminated flat frames. Variances are for the frame differences.
[[nodiscard]] SensorCharacterization calculateSensorCharacterization(
    double biasMeanAdu,
    double biasDifferenceVarianceAduSquared,
    double flatMeanAdu,
    double flatDifferenceVarianceAduSquared,
    double saturationAdu,
    std::uint32_t bitDepth);

struct SpectralScanSettings {
    double startWavelengthNanometers{400.0};
    double endWavelengthNanometers{700.0};
    double stepNanometers{5.0};
    double exposureMilliseconds{20.0};
    double intervalMilliseconds{50.0};
    std::uint32_t integrationsPerPoint{10};
    bool bidirectional{false};
};

struct SpectralScanPoint {
    std::uint32_t index{};
    double wavelengthNanometers{};
    bool reversePass{false};
    double elapsedSeconds{};
};

struct SpectralScanPlan {
    std::vector<SpectralScanPoint> points;
    std::uint64_t totalIntegrations{};
    double estimatedDurationSeconds{};
    double spectralRangeNanometers{};
};

[[nodiscard]] SpectralScanPlan planSpectralScan(
    const SpectralScanSettings& settings);

struct SpectralLineMeasurement {
    double restWavelengthNanometers{};
    double observedWavelengthNanometers{};
    double wavelengthShiftNanometers{};
    double fullWidthHalfMaximumNanometers{};
    double resolvingPower{};
    double velocityResolutionKilometersPerSecond{};
    double radialVelocityKilometersPerSecond{};
};

// Converts a calibrated line centroid and FWHM into resolving power, velocity
// resolution and relativistic line-of-sight velocity. Positive velocity means
// redshift/recession; negative velocity means blueshift/approach.
[[nodiscard]] SpectralLineMeasurement analyzeSpectralLine(
    double restWavelengthNanometers,
    double observedWavelengthNanometers,
    double fullWidthHalfMaximumNanometers);

[[nodiscard]] AtmosphericDispersionCalculation calculateAtmosphericDispersion(
    double altitudeDegrees,
    double pressureHectopascals,
    double temperatureCelsius,
    double relativeHumidityPercent,
    double blueWavelengthNanometers,
    double redWavelengthNanometers,
    double imageScaleArcsecondsPerPixel);

struct BrightTransientSettings {
    std::uint32_t baselineFrames{30};
    double thresholdSigma{7.0};
    double minimumDeltaAdu{30.0};
    double minimumNoiseAdu{3.0};
    std::uint32_t minimumClusterSamples{2};
    // Impact flashes are compact. A broader positive footprint, or a paired
    // dark edge, is much more likely to be target motion/seeing deformation.
    std::uint32_t maximumActiveSamples{32};
    double maximumNegativeToPositiveRatio{0.25};
    std::uint32_t cooldownFrames{20};
    std::uint32_t maximumGridWidth{192};
    std::uint32_t maximumGridHeight{144};
};

struct BrightTransientResult {
    bool baselineReady{false};
    bool detected{false};
    std::uint32_t baselineSamples{};
    std::uint64_t eventCount{};
    std::uint64_t sequence{};
    double x{};
    double y{};
    double deltaAdu{};
    double significanceSigma{};
    double commonBrightnessShiftAdu{};
    std::uint32_t positiveActiveSamples{};
    std::uint32_t negativeActiveSamples{};
    bool rejectedAsMotionOrBroadChange{false};
};

// Detects short, spatially-localised bright flashes while rejecting global
// exposure/transparency changes. Intended for impact-flash monitoring and
// other high-speed transient work; it never changes the source frame.
class BrightTransientDetector {
public:
    void reset() noexcept;
    [[nodiscard]] BrightTransientResult update(
        const Frame& frame, const BrightTransientSettings& settings = {});
    [[nodiscard]] std::uint64_t eventCount() const noexcept { return eventCount_; }

private:
    std::uint32_t frameWidth_{};
    std::uint32_t frameHeight_{};
    std::uint32_t stepX_{};
    std::uint32_t stepY_{};
    std::uint32_t gridWidth_{};
    std::uint32_t gridHeight_{};
    std::uint32_t baselineSamples_{};
    std::uint32_t baselineTarget_{};
    std::uint32_t cooldownRemaining_{};
    std::uint64_t eventCount_{};
    std::vector<double> mean_;
    std::vector<double> varianceOrM2_;
};

} // namespace planetcapture
