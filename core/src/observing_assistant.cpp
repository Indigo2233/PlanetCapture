#include "planetcapture/core/observing_assistant.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace planetcapture {
namespace {

constexpr double kArcsecondsPerRadian = 206'264.80624709636;

}

void SeeingTriggerController::configure(const SeeingTriggerSettings& settings)
{
    if (!std::isfinite(settings.qualityThreshold) ||
        settings.qualityThreshold < 0.0 || settings.qualityThreshold > 100.0) {
        throw std::invalid_argument("Seeing quality threshold must be between 0 and 100");
    }
    if (settings.consecutiveSamples == 0 || settings.maximumCaptures == 0 ||
        settings.cooldown.count() < 0) {
        throw std::invalid_argument("Seeing trigger counts and cooldown must be positive");
    }
    settings_ = settings;
    consecutiveAboveThreshold_ = 0;
}

void SeeingTriggerController::arm(Clock::time_point now)
{
    armed_ = true;
    captureInProgress_ = false;
    consecutiveAboveThreshold_ = 0;
    capturesStarted_ = 0;
    cooldownUntil_ = now;
}

void SeeingTriggerController::disarm() noexcept
{
    armed_ = false;
    consecutiveAboveThreshold_ = 0;
}

SeeingTriggerDecision SeeingTriggerController::sample(
    double quality, bool captureAvailable, Clock::time_point now)
{
    if (!armed_ || captureInProgress_) return SeeingTriggerDecision::None;
    if (capturesStarted_ >= settings_.maximumCaptures) {
        armed_ = false;
        consecutiveAboveThreshold_ = 0;
        return SeeingTriggerDecision::MaximumCapturesReached;
    }
    if (!captureAvailable || now < cooldownUntil_ || !std::isfinite(quality)) {
        consecutiveAboveThreshold_ = 0;
        return SeeingTriggerDecision::None;
    }
    if (quality < settings_.qualityThreshold) {
        consecutiveAboveThreshold_ = 0;
        return SeeingTriggerDecision::None;
    }
    ++consecutiveAboveThreshold_;
    if (consecutiveAboveThreshold_ < settings_.consecutiveSamples) {
        return SeeingTriggerDecision::None;
    }
    consecutiveAboveThreshold_ = 0;
    ++capturesStarted_;
    captureInProgress_ = true;
    return SeeingTriggerDecision::StartCapture;
}

void SeeingTriggerController::captureStartFailed() noexcept
{
    if (!captureInProgress_) return;
    captureInProgress_ = false;
    if (capturesStarted_ > 0) --capturesStarted_;
    consecutiveAboveThreshold_ = 0;
}

bool SeeingTriggerController::captureFinished(Clock::time_point now) noexcept
{
    if (!captureInProgress_) return false;
    captureInProgress_ = false;
    consecutiveAboveThreshold_ = 0;
    cooldownUntil_ = now + settings_.cooldown;
    if (capturesStarted_ >= settings_.maximumCaptures) {
        armed_ = false;
        return true;
    }
    return false;
}

SeeingTriggerSnapshot SeeingTriggerController::snapshot(Clock::time_point now) const noexcept
{
    const auto remaining = now < cooldownUntil_
        ? std::chrono::duration_cast<std::chrono::milliseconds>(cooldownUntil_ - now)
        : std::chrono::milliseconds{0};
    return {
        armed_, captureInProgress_, consecutiveAboveThreshold_, capturesStarted_, remaining};
}

SamplingCalculation calculateSampling(
    double pixelSizeMicrometers,
    double focalLengthMillimeters,
    double apertureMillimeters,
    double wavelengthNanometers)
{
    if (!std::isfinite(pixelSizeMicrometers) || pixelSizeMicrometers <= 0.0 ||
        !std::isfinite(focalLengthMillimeters) || focalLengthMillimeters <= 0.0 ||
        !std::isfinite(apertureMillimeters) || apertureMillimeters <= 0.0 ||
        !std::isfinite(wavelengthNanometers) || wavelengthNanometers <= 0.0) {
        throw std::invalid_argument("Sampling inputs must be finite positive values");
    }

    const double imageScale = 206.26480624709636 * pixelSizeMicrometers /
                              focalLengthMillimeters;
    const double rayleigh = 1.22 * (wavelengthNanometers * 1.0e-9) /
                            (apertureMillimeters * 1.0e-3) * kArcsecondsPerRadian;
    const double nyquistScale = rayleigh * 0.5;
    const double nyquistFocalLength =
        206.26480624709636 * pixelSizeMicrometers / nyquistScale;
    return {
        imageScale,
        rayleigh,
        nyquistScale,
        focalLengthMillimeters / apertureMillimeters,
        nyquistFocalLength,
        nyquistFocalLength / apertureMillimeters,
        nyquistScale / imageScale,
    };
}

void PreviewStabilizer::configure(const PreviewStabilizationSettings& settings)
{
    if (!std::isfinite(settings.smoothingFactor) ||
        settings.smoothingFactor <= 0.0 || settings.smoothingFactor > 1.0 ||
        !std::isfinite(settings.maximumCorrectionPixels) ||
        settings.maximumCorrectionPixels <= 0.0 ||
        settings.maximumMissingSamples == 0) {
        throw std::invalid_argument("Invalid preview stabilization settings");
    }
    settings_ = settings;
    reset();
}

void PreviewStabilizer::reset() noexcept
{
    locked_ = false;
    latestMeasurementValid_ = false;
    referenceX_ = 0.0;
    referenceY_ = 0.0;
    correctionX_ = 0.0;
    correctionY_ = 0.0;
    missingSamples_ = 0;
}

PreviewStabilizationSnapshot PreviewStabilizer::update(
    double measuredX, double measuredY, bool valid) noexcept
{
    latestMeasurementValid_ = valid && std::isfinite(measuredX) &&
                              std::isfinite(measuredY);
    if (!latestMeasurementValid_) {
        if (locked_) {
            ++missingSamples_;
            if (missingSamples_ > settings_.maximumMissingSamples) reset();
        }
        return snapshot();
    }

    missingSamples_ = 0;
    if (!locked_) {
        locked_ = true;
        referenceX_ = measuredX;
        referenceY_ = measuredY;
        correctionX_ = 0.0;
        correctionY_ = 0.0;
        return snapshot();
    }

    const double desiredX = referenceX_ - measuredX;
    const double desiredY = referenceY_ - measuredY;
    correctionX_ += settings_.smoothingFactor * (desiredX - correctionX_);
    correctionY_ += settings_.smoothingFactor * (desiredY - correctionY_);
    const double magnitude = std::hypot(correctionX_, correctionY_);
    if (magnitude > settings_.maximumCorrectionPixels) {
        const double scale = settings_.maximumCorrectionPixels / magnitude;
        correctionX_ *= scale;
        correctionY_ *= scale;
    }
    return snapshot();
}

PreviewStabilizationSnapshot PreviewStabilizer::snapshot() const noexcept
{
    return {locked_, latestMeasurementValid_, correctionX_, correctionY_, missingSamples_};
}

CaptureQualitySummary summarizeCaptureQuality(
    std::span<const double> qualitySamples,
    std::span<const double> saturatedFractions)
{
    std::vector<double> validQuality;
    validQuality.reserve(qualitySamples.size());
    for (const double value : qualitySamples) {
        if (std::isfinite(value)) validQuality.push_back(value);
    }
    if (validQuality.empty()) return {};

    CaptureQualitySummary result;
    result.sampleCount = validQuality.size();
    const auto [minimum, maximum] = std::minmax_element(
        validQuality.cbegin(), validQuality.cend());
    result.minimum = *minimum;
    result.maximum = *maximum;
    result.mean = std::accumulate(validQuality.cbegin(), validQuality.cend(), 0.0) /
                  static_cast<double>(validQuality.size());
    double squareSum = 0.0;
    for (const double value : validQuality) {
        const double delta = value - result.mean;
        squareSum += delta * delta;
    }
    result.standardDeviation = std::sqrt(
        squareSum / static_cast<double>(validQuality.size()));

    std::sort(validQuality.begin(), validQuality.end());
    const auto percentile = [&validQuality](double fraction) {
        const double position = fraction * static_cast<double>(validQuality.size() - 1U);
        const auto lower = static_cast<std::size_t>(std::floor(position));
        const auto upper = static_cast<std::size_t>(std::ceil(position));
        const double weight = position - static_cast<double>(lower);
        return validQuality[lower] * (1.0 - weight) + validQuality[upper] * weight;
    };
    result.median = percentile(0.5);
    result.percentile90 = percentile(0.9);

    if (qualitySamples.size() >= 2) {
        auto first = std::find_if(qualitySamples.begin(), qualitySamples.end(),
                                  [](double value) { return std::isfinite(value); });
        auto last = std::find_if(qualitySamples.rbegin(), qualitySamples.rend(),
                                 [](double value) { return std::isfinite(value); });
        if (first != qualitySamples.end() && last != qualitySamples.rend()) {
            result.trendPer100Samples = (*last - *first) * 100.0 /
                static_cast<double>(std::max<std::size_t>(1, validQuality.size() - 1U));
        }
    }

    double saturationSum = 0.0;
    std::size_t saturationCount = 0;
    for (const double value : saturatedFractions) {
        if (!std::isfinite(value)) continue;
        saturationSum += std::clamp(value, 0.0, 1.0);
        ++saturationCount;
    }
    if (saturationCount > 0) {
        result.averageSaturatedFraction = saturationSum /
            static_cast<double>(saturationCount);
    }
    return result;
}

std::string_view solarSystemTargetName(SolarSystemTarget target) noexcept
{
    switch (target) {
    case SolarSystemTarget::Sun: return "Sun";
    case SolarSystemTarget::Moon: return "Moon";
    case SolarSystemTarget::Mercury: return "Mercury";
    case SolarSystemTarget::Venus: return "Venus";
    case SolarSystemTarget::Mars: return "Mars";
    case SolarSystemTarget::Jupiter: return "Jupiter";
    case SolarSystemTarget::Saturn: return "Saturn";
    case SolarSystemTarget::Uranus: return "Uranus";
    case SolarSystemTarget::Neptune: return "Neptune";
    case SolarSystemTarget::Generic: return "Generic";
    }
    return "Generic";
}

PlanetaryCapturePlan planPlanetaryCapture(
    SolarSystemTarget target,
    double framesPerSecond,
    std::uint64_t bytesPerFrame,
    double requestedDurationSeconds)
{
    if (!std::isfinite(framesPerSecond) || framesPerSecond <= 0.0 ||
        bytesPerFrame == 0 || !std::isfinite(requestedDurationSeconds) ||
        requestedDurationSeconds < 0.0) {
        throw std::invalid_argument("Invalid planetary capture planning inputs");
    }
    double conservativeDuration = 180.0;
    switch (target) {
    case SolarSystemTarget::Jupiter: conservativeDuration = 120.0; break;
    case SolarSystemTarget::Mars: conservativeDuration = 180.0; break;
    case SolarSystemTarget::Saturn: conservativeDuration = 240.0; break;
    case SolarSystemTarget::Mercury:
    case SolarSystemTarget::Venus: conservativeDuration = 240.0; break;
    case SolarSystemTarget::Sun:
    case SolarSystemTarget::Moon: conservativeDuration = 300.0; break;
    case SolarSystemTarget::Uranus:
    case SolarSystemTarget::Neptune: conservativeDuration = 600.0; break;
    case SolarSystemTarget::Generic: break;
    }
    const double duration = requestedDurationSeconds > 0.0
        ? std::min(requestedDurationSeconds, conservativeDuration)
        : conservativeDuration;
    const auto frames = static_cast<std::uint64_t>(std::max(
        1.0, std::floor(duration * framesPerSecond)));
    const auto maximumFrames = std::numeric_limits<std::uint64_t>::max() /
                               bytesPerFrame;
    const auto boundedFrames = std::min(frames, maximumFrames);
    const auto bytes = boundedFrames * bytesPerFrame;
    return {
        conservativeDuration,
        boundedFrames,
        bytes,
        framesPerSecond * static_cast<double>(bytesPerFrame) / 1'000'000.0,
        static_cast<double>(bytes) / 1'000'000'000.0,
    };
}

CaptureLinkAssessment assessCaptureLink(
    double framesPerSecond,
    std::uint64_t bytesPerFrame,
    double exposureMicroseconds,
    double safeStorageMegabytesPerSecond)
{
    if (!std::isfinite(framesPerSecond) || framesPerSecond <= 0.0 ||
        bytesPerFrame == 0 || !std::isfinite(exposureMicroseconds) ||
        exposureMicroseconds <= 0.0 ||
        !std::isfinite(safeStorageMegabytesPerSecond) ||
        safeStorageMegabytesPerSecond < 0.0) {
        throw std::invalid_argument("Invalid capture link assessment inputs");
    }
    CaptureLinkAssessment result;
    result.requestedFramesPerSecond = framesPerSecond;
    result.requestedMegabytesPerSecond = framesPerSecond *
        static_cast<double>(bytesPerFrame) / 1'000'000.0;
    result.exposureDutyPercent = exposureMicroseconds * framesPerSecond /
                                 10'000.0;
    result.exposureLimitedFramesPerSecond = 1'000'000.0 / exposureMicroseconds;
    result.storageMeasured = safeStorageMegabytesPerSecond > 0.0;
    result.storageLimitedFramesPerSecond = result.storageMeasured
        ? safeStorageMegabytesPerSecond * 1'000'000.0 /
              static_cast<double>(bytesPerFrame)
        : std::numeric_limits<double>::infinity();
    result.sustainableFramesPerSecond = std::min(
        result.exposureLimitedFramesPerSecond,
        result.storageLimitedFramesPerSecond);
    result.storageHeadroomPercent = result.storageMeasured
        ? (safeStorageMegabytesPerSecond - result.requestedMegabytesPerSecond) /
              safeStorageMegabytesPerSecond * 100.0
        : 0.0;
    const bool exposureSafe = framesPerSecond <=
                              result.exposureLimitedFramesPerSecond * 1.001;
    const bool storageSafe = !result.storageMeasured ||
        framesPerSecond <= result.storageLimitedFramesPerSecond * 1.001;
    result.safe = exposureSafe && storageSafe;
    if (!exposureSafe && (!result.storageMeasured ||
        result.exposureLimitedFramesPerSecond <=
            result.storageLimitedFramesPerSecond)) {
        result.limitingFactor = CaptureLinkLimit::ExposureCadence;
    } else if (!storageSafe) {
        result.limitingFactor = CaptureLinkLimit::StorageThroughput;
    }
    return result;
}

DerotationPlan planPlanetaryDerotation(
    SolarSystemTarget target,
    double totalDurationSeconds,
    double maximumRotationPerSegmentDegrees)
{
    if (!std::isfinite(totalDurationSeconds) || totalDurationSeconds <= 0.0 ||
        !std::isfinite(maximumRotationPerSegmentDegrees) ||
        maximumRotationPerSegmentDegrees <= 0.0 ||
        maximumRotationPerSegmentDegrees > 30.0) {
        throw std::invalid_argument("Invalid derotation planning inputs");
    }
    double rotationPeriodMinutes = std::numeric_limits<double>::infinity();
    switch (target) {
    case SolarSystemTarget::Sun: rotationPeriodMinutes = 25.38 * 24.0 * 60.0; break;
    case SolarSystemTarget::Moon: rotationPeriodMinutes = 27.32 * 24.0 * 60.0; break;
    case SolarSystemTarget::Mercury: rotationPeriodMinutes = 58.646 * 24.0 * 60.0; break;
    case SolarSystemTarget::Venus: rotationPeriodMinutes = 243.0 * 24.0 * 60.0; break;
    case SolarSystemTarget::Mars: rotationPeriodMinutes = 24.6229 * 60.0; break;
    case SolarSystemTarget::Jupiter: rotationPeriodMinutes = 9.925 * 60.0; break;
    case SolarSystemTarget::Saturn: rotationPeriodMinutes = 10.7 * 60.0; break;
    case SolarSystemTarget::Uranus: rotationPeriodMinutes = 17.24 * 60.0; break;
    case SolarSystemTarget::Neptune: rotationPeriodMinutes = 16.11 * 60.0; break;
    case SolarSystemTarget::Generic: break;
    }
    if (!std::isfinite(rotationPeriodMinutes)) {
        return {0.0, totalDurationSeconds, 0.0, 1};
    }
    const double rate = 360.0 / rotationPeriodMinutes;
    const double maximumSegmentSeconds = maximumRotationPerSegmentDegrees /
                                         rate * 60.0;
    const auto segments = static_cast<std::uint32_t>(std::max(
        1.0, std::ceil(totalDurationSeconds / maximumSegmentSeconds)));
    return {
        rate,
        maximumSegmentSeconds,
        rate * totalDurationSeconds / 60.0,
        segments,
    };
}

RecommendedRoi recommendTrackingRoi(
    std::uint32_t sensorWidth,
    std::uint32_t sensorHeight,
    double centroidX,
    double centroidY,
    double targetDiameterPixels,
    double marginFactor,
    std::uint32_t alignment,
    std::uint32_t minimumSize)
{
    if (sensorWidth == 0 || sensorHeight == 0 ||
        !std::isfinite(centroidX) || !std::isfinite(centroidY) ||
        !std::isfinite(targetDiameterPixels) || targetDiameterPixels <= 0.0 ||
        !std::isfinite(marginFactor) || marginFactor < 1.0 || alignment == 0 ||
        minimumSize == 0) {
        return {};
    }
    const auto alignUp = [alignment](double value) {
        const auto integral = static_cast<std::uint64_t>(std::ceil(value));
        return static_cast<std::uint32_t>(
            ((integral + alignment - 1U) / alignment) * alignment);
    };
    const auto fitSize = [alignment, minimumSize](std::uint32_t requested,
                                                  std::uint32_t available) {
        const auto floorAligned = available - available % alignment;
        const auto desired = std::max(minimumSize, requested);
        return std::min(available, std::min(desired,
            floorAligned == 0 ? available : floorAligned));
    };
    const auto requested = alignUp(targetDiameterPixels * marginFactor);
    const auto width = fitSize(requested, sensorWidth);
    const auto height = fitSize(requested, sensorHeight);
    const auto alignedCoordinate = [alignment](double value, std::uint32_t maximum) {
        const auto clamped = static_cast<std::uint32_t>(std::clamp(
            std::floor(value), 0.0, static_cast<double>(maximum)));
        return std::min(maximum, clamped - clamped % alignment);
    };
    const auto maximumX = sensorWidth - width;
    const auto maximumY = sensorHeight - height;
    const auto x = alignedCoordinate(centroidX - width * 0.5, maximumX);
    const auto y = alignedCoordinate(centroidY - height * 0.5, maximumY);
    return {
        x, y, width, height,
        std::max(0.0, (std::min(width, height) - targetDiameterPixels) * 0.5),
        width >= targetDiameterPixels && height >= targetDiameterPixels,
    };
}

void TargetDriftTracker::reset() noexcept
{
    samples_.clear();
    snapshot_ = {};
}

TargetDriftSnapshot TargetDriftTracker::add(
    double elapsedSeconds,
    double centroidX,
    double centroidY,
    std::uint32_t frameWidth,
    std::uint32_t frameHeight,
    double targetRadiusPixels,
    double safetyMarginPixels)
{
    if (!std::isfinite(elapsedSeconds) || !std::isfinite(centroidX) ||
        !std::isfinite(centroidY) || !std::isfinite(targetRadiusPixels) ||
        !std::isfinite(safetyMarginPixels) || frameWidth == 0 || frameHeight == 0 ||
        targetRadiusPixels < 0.0 || safetyMarginPixels < 0.0) {
        return snapshot_;
    }
    if (!samples_.empty() && elapsedSeconds <= samples_.back().seconds) return snapshot_;
    samples_.push_back({elapsedSeconds, centroidX, centroidY});
    while (samples_.size() > 120 ||
           (!samples_.empty() && elapsedSeconds - samples_.front().seconds > 30.0)) {
        samples_.pop_front();
    }
    snapshot_ = {};
    snapshot_.sampleCount = static_cast<std::uint32_t>(samples_.size());
    if (samples_.size() < 4 || samples_.back().seconds - samples_.front().seconds < 0.5) {
        return snapshot_;
    }
    const double count = static_cast<double>(samples_.size());
    double meanTime = 0.0, meanX = 0.0, meanY = 0.0;
    for (const auto& sample : samples_) {
        meanTime += sample.seconds;
        meanX += sample.x;
        meanY += sample.y;
    }
    meanTime /= count;
    meanX /= count;
    meanY /= count;
    double timeVariance = 0.0, covarianceX = 0.0, covarianceY = 0.0;
    for (const auto& sample : samples_) {
        const double timeDelta = sample.seconds - meanTime;
        timeVariance += timeDelta * timeDelta;
        covarianceX += timeDelta * (sample.x - meanX);
        covarianceY += timeDelta * (sample.y - meanY);
    }
    if (timeVariance <= 1.0e-9) return snapshot_;
    snapshot_.velocityXPixelPerSecond = covarianceX / timeVariance;
    snapshot_.velocityYPixelPerSecond = covarianceY / timeVariance;
    snapshot_.speedPixelPerSecond = std::hypot(
        snapshot_.velocityXPixelPerSecond, snapshot_.velocityYPixelPerSecond);

    const auto& latest = samples_.back();
    const double inset = targetRadiusPixels + safetyMarginPixels;
    double secondsUntilEdge = std::numeric_limits<double>::infinity();
    const auto updateEta = [&secondsUntilEdge](double distance, double velocity) {
        if (velocity > 1.0e-6) {
            secondsUntilEdge = std::min(secondsUntilEdge, std::max(0.0, distance / velocity));
        }
    };
    updateEta(static_cast<double>(frameWidth) - inset - latest.x,
              snapshot_.velocityXPixelPerSecond);
    updateEta(latest.x - inset, -snapshot_.velocityXPixelPerSecond);
    updateEta(static_cast<double>(frameHeight) - inset - latest.y,
              snapshot_.velocityYPixelPerSecond);
    updateEta(latest.y - inset, -snapshot_.velocityYPixelPerSecond);
    snapshot_.secondsUntilEdge = secondsUntilEdge;
    snapshot_.valid = true;
    return snapshot_;
}

FlatExposureAdvice adviseFlatExposure(
    double measuredMeanLuma,
    double saturatedFraction,
    double currentExposureMicroseconds,
    double targetLevelPercent,
    double tolerancePercent,
    double minimumExposureMicroseconds,
    double maximumExposureMicroseconds)
{
    if (!std::isfinite(measuredMeanLuma) || measuredMeanLuma < 0.0 ||
        measuredMeanLuma > 255.0 || !std::isfinite(saturatedFraction) ||
        saturatedFraction < 0.0 || saturatedFraction > 1.0 ||
        !std::isfinite(currentExposureMicroseconds) || currentExposureMicroseconds <= 0.0 ||
        !std::isfinite(targetLevelPercent) || targetLevelPercent <= 0.0 ||
        targetLevelPercent >= 100.0 || !std::isfinite(tolerancePercent) ||
        tolerancePercent < 0.0 || minimumExposureMicroseconds <= 0.0 ||
        maximumExposureMicroseconds < minimumExposureMicroseconds) {
        throw std::invalid_argument("Invalid flat exposure inputs");
    }
    const double measuredPercent = measuredMeanLuma / 255.0 * 100.0;
    const double safeMeasured = std::max(measuredPercent, 0.1);
    const double rawScale = targetLevelPercent / safeMeasured;
    const double scale = std::clamp(rawScale, 0.1, 10.0);
    FlatExposureState state = FlatExposureState::Ready;
    if (saturatedFraction > 0.001 || measuredPercent >= 95.0) {
        state = FlatExposureState::Saturated;
    } else if (measuredPercent < targetLevelPercent - tolerancePercent) {
        state = FlatExposureState::TooDark;
    } else if (measuredPercent > targetLevelPercent + tolerancePercent) {
        state = FlatExposureState::TooBright;
    }
    return {
        state,
        measuredPercent,
        targetLevelPercent,
        std::clamp(currentExposureMicroseconds * scale,
                   minimumExposureMicroseconds, maximumExposureMicroseconds),
        scale,
    };
}

} // namespace planetcapture
