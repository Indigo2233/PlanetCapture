#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <span>
#include <string_view>

namespace planetcapture {

struct SeeingTriggerSettings {
    double qualityThreshold{50.0};
    std::uint32_t consecutiveSamples{3};
    std::uint32_t maximumCaptures{10};
    std::chrono::milliseconds cooldown{5'000};
};

enum class SeeingTriggerDecision {
    None,
    StartCapture,
    MaximumCapturesReached,
};

struct SeeingTriggerSnapshot {
    bool armed{false};
    bool captureInProgress{false};
    std::uint32_t consecutiveAboveThreshold{0};
    std::uint32_t capturesStarted{0};
    std::chrono::milliseconds cooldownRemaining{0};
};

class SeeingTriggerController {
public:
    using Clock = std::chrono::steady_clock;

    void configure(const SeeingTriggerSettings& settings);
    void arm(Clock::time_point now = Clock::now());
    void disarm() noexcept;

    [[nodiscard]] SeeingTriggerDecision sample(
        double quality, bool captureAvailable,
        Clock::time_point now = Clock::now());
    void captureStartFailed() noexcept;
    [[nodiscard]] bool captureFinished(Clock::time_point now = Clock::now()) noexcept;
    [[nodiscard]] SeeingTriggerSnapshot snapshot(
        Clock::time_point now = Clock::now()) const noexcept;
    [[nodiscard]] const SeeingTriggerSettings& settings() const noexcept { return settings_; }

private:
    SeeingTriggerSettings settings_;
    bool armed_{false};
    bool captureInProgress_{false};
    std::uint32_t consecutiveAboveThreshold_{0};
    std::uint32_t capturesStarted_{0};
    Clock::time_point cooldownUntil_{};
};

struct SamplingCalculation {
    double imageScaleArcsecondsPerPixel{};
    double rayleighResolutionArcseconds{};
    double nyquistImageScaleArcsecondsPerPixel{};
    double currentFocalRatio{};
    double nyquistFocalLengthMillimeters{};
    double nyquistFocalRatio{};
    double samplingRatio{};
};

[[nodiscard]] SamplingCalculation calculateSampling(
    double pixelSizeMicrometers,
    double focalLengthMillimeters,
    double apertureMillimeters,
    double wavelengthNanometers);

struct PreviewStabilizationSettings {
    double smoothingFactor{0.35};
    double maximumCorrectionPixels{120.0};
    std::uint32_t maximumMissingSamples{5};
};

struct PreviewStabilizationSnapshot {
    bool locked{false};
    bool latestMeasurementValid{false};
    double correctionX{};
    double correctionY{};
    std::uint32_t missingSamples{};
};

class PreviewStabilizer {
public:
    void configure(const PreviewStabilizationSettings& settings);
    void reset() noexcept;
    [[nodiscard]] PreviewStabilizationSnapshot update(
        double measuredX, double measuredY, bool valid) noexcept;
    [[nodiscard]] PreviewStabilizationSnapshot snapshot() const noexcept;

private:
    PreviewStabilizationSettings settings_;
    bool locked_{false};
    bool latestMeasurementValid_{false};
    double referenceX_{};
    double referenceY_{};
    double correctionX_{};
    double correctionY_{};
    std::uint32_t missingSamples_{};
};

struct CaptureQualitySummary {
    std::uint64_t sampleCount{};
    double minimum{};
    double mean{};
    double median{};
    double percentile90{};
    double maximum{};
    double standardDeviation{};
    double trendPer100Samples{};
    double averageSaturatedFraction{};
};

[[nodiscard]] CaptureQualitySummary summarizeCaptureQuality(
    std::span<const double> qualitySamples,
    std::span<const double> saturatedFractions = {});

enum class SolarSystemTarget {
    Generic,
    Sun,
    Moon,
    Mercury,
    Venus,
    Mars,
    Jupiter,
    Saturn,
    Uranus,
    Neptune,
};

[[nodiscard]] std::string_view solarSystemTargetName(
    SolarSystemTarget target) noexcept;

struct PlanetaryCapturePlan {
    double conservativeDurationSeconds{};
    std::uint64_t recommendedFrames{};
    std::uint64_t estimatedBytes{};
    double estimatedWriteMegabytesPerSecond{};
    double estimatedSizeGigabytes{};
};

[[nodiscard]] PlanetaryCapturePlan planPlanetaryCapture(
    SolarSystemTarget target,
    double framesPerSecond,
    std::uint64_t bytesPerFrame,
    double requestedDurationSeconds = 0.0);

enum class CaptureLinkLimit {
    None,
    ExposureCadence,
    StorageThroughput,
};

struct CaptureLinkAssessment {
    double requestedFramesPerSecond{};
    double requestedMegabytesPerSecond{};
    double exposureDutyPercent{};
    double exposureLimitedFramesPerSecond{};
    double storageLimitedFramesPerSecond{};
    double sustainableFramesPerSecond{};
    double storageHeadroomPercent{};
    CaptureLinkLimit limitingFactor{CaptureLinkLimit::None};
    bool storageMeasured{false};
    bool safe{false};
};

// Predicts whether the requested cadence can be sustained by exposure time and
// the measured conservative disk rate. A non-positive disk rate means unknown.
[[nodiscard]] CaptureLinkAssessment assessCaptureLink(
    double framesPerSecond,
    std::uint64_t bytesPerFrame,
    double exposureMicroseconds,
    double safeStorageMegabytesPerSecond = 0.0);

struct DerotationPlan {
    double estimatedRotationDegreesPerMinute{};
    double maximumSegmentSeconds{};
    double plannedRotationDegrees{};
    std::uint32_t recommendedSegments{1};
};

[[nodiscard]] DerotationPlan planPlanetaryDerotation(
    SolarSystemTarget target,
    double totalDurationSeconds,
    double maximumRotationPerSegmentDegrees = 1.0);

struct RecommendedRoi {
    std::uint32_t x{};
    std::uint32_t y{};
    std::uint32_t width{};
    std::uint32_t height{};
    double marginPixels{};
    bool valid{false};
};

[[nodiscard]] RecommendedRoi recommendTrackingRoi(
    std::uint32_t sensorWidth,
    std::uint32_t sensorHeight,
    double centroidX,
    double centroidY,
    double targetDiameterPixels,
    double marginFactor = 1.8,
    std::uint32_t alignment = 8,
    std::uint32_t minimumSize = 64);

struct TargetDriftSnapshot {
    bool valid{false};
    std::uint32_t sampleCount{};
    double velocityXPixelPerSecond{};
    double velocityYPixelPerSecond{};
    double speedPixelPerSecond{};
    double secondsUntilEdge{};
};

class TargetDriftTracker {
public:
    void reset() noexcept;
    TargetDriftSnapshot add(
        double elapsedSeconds,
        double centroidX,
        double centroidY,
        std::uint32_t frameWidth,
        std::uint32_t frameHeight,
        double targetRadiusPixels,
        double safetyMarginPixels = 8.0);
    [[nodiscard]] TargetDriftSnapshot snapshot() const noexcept { return snapshot_; }

private:
    struct Sample {
        double seconds{};
        double x{};
        double y{};
    };
    std::deque<Sample> samples_;
    TargetDriftSnapshot snapshot_;
};

enum class FlatExposureState {
    Ready,
    TooDark,
    TooBright,
    Saturated,
};

struct FlatExposureAdvice {
    FlatExposureState state{FlatExposureState::TooDark};
    double measuredLevelPercent{};
    double targetLevelPercent{};
    double recommendedExposureMicroseconds{};
    double exposureScale{};
};

[[nodiscard]] FlatExposureAdvice adviseFlatExposure(
    double measuredMeanLuma,
    double saturatedFraction,
    double currentExposureMicroseconds,
    double targetLevelPercent = 50.0,
    double tolerancePercent = 5.0,
    double minimumExposureMicroseconds = 1.0,
    double maximumExposureMicroseconds = 60'000'000.0);

} // namespace planetcapture
