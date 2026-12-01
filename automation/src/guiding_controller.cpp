#include "planetcapture/automation/guiding_controller.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace planetcapture {
namespace {

void validate(const GuidingSettings& settings)
{
    if (!std::isfinite(settings.rightAscensionAggressiveness) ||
        !std::isfinite(settings.declinationAggressiveness) ||
        !std::isfinite(settings.minimumMovePixels) ||
        !std::isfinite(settings.millisecondsPerPixel) ||
        settings.rightAscensionAggressiveness < 0.0 ||
        settings.rightAscensionAggressiveness > 1.0 ||
        settings.declinationAggressiveness < 0.0 ||
        settings.declinationAggressiveness > 1.0 ||
        settings.minimumMovePixels < 0.0 ||
        settings.millisecondsPerPixel <= 0.0 ||
        settings.maximumPulseMilliseconds == 0 ||
        !std::isfinite(settings.stopThresholdFactor) ||
        settings.stopThresholdFactor < 0.0 ||
        settings.stopThresholdFactor >= 1.0 ||
        settings.activationSamples == 0) {
        throw std::invalid_argument("Invalid guiding settings");
    }
}

template <typename AxisState>
GuideAxisCorrection correctionFor(double error, double aggressiveness,
                                  GuideDirection positiveDirection,
                                  GuideDirection negativeDirection,
                                  const GuidingSettings& settings,
                                  AxisState& state)
{
    GuideAxisCorrection result;
    result.errorPixels = error;
    result.direction = error > 0.0 ? positiveDirection : negativeDirection;
    const double magnitude = std::abs(error);
    const double stopThreshold =
        settings.minimumMovePixels * settings.stopThresholdFactor;

    if (!state.correcting) {
        if (magnitude <= settings.minimumMovePixels) {
            state.outsideSamples = 0;
            return result;
        }
        state.outsideSamples = std::min(
            settings.activationSamples, state.outsideSamples + 1U);
        if (state.outsideSamples < settings.activationSamples) {
            result.waitingForConfirmation = true;
            return result;
        }
        state.correcting = true;
    } else if (magnitude <= stopThreshold) {
        state = {};
        return result;
    }

    result.correcting = true;
    const double effectiveError = std::max(0.0, magnitude - stopThreshold);
    const double requested =
        effectiveError * settings.millisecondsPerPixel * aggressiveness;
    result.pulseMilliseconds = static_cast<std::uint32_t>(std::clamp(
        std::llround(requested), 0LL,
        static_cast<long long>(settings.maximumPulseMilliseconds)));
    if (effectiveError > 0.0 && aggressiveness > 0.0 &&
        result.pulseMilliseconds == 0) {
        result.pulseMilliseconds = 1;
    }
    return result;
}

} // namespace

GuidingController::GuidingController(GuidingSettings settings)
    : settings_(settings)
{
    validate(settings_);
}

void GuidingController::setSettings(GuidingSettings settings)
{
    validate(settings);
    settings_ = settings;
}

const GuidingSettings& GuidingController::settings() const noexcept
{
    return settings_;
}

void GuidingController::reset() noexcept
{
    rightAscensionState_ = {};
    declinationState_ = {};
}

GuideCorrection GuidingController::compute(const GuideMeasurement& measurement)
{
    GuideCorrection result;
    if (!measurement.valid || !std::isfinite(measurement.x) ||
        !std::isfinite(measurement.y) || !std::isfinite(measurement.targetX) ||
        !std::isfinite(measurement.targetY)) {
        return result;
    }
    result.valid = true;
    result.rightAscension = correctionFor(
        measurement.x - measurement.targetX,
        settings_.rightAscensionAggressiveness,
        GuideDirection::West, GuideDirection::East,
        settings_, rightAscensionState_);
    result.declination = correctionFor(
        measurement.y - measurement.targetY,
        settings_.declinationAggressiveness,
        GuideDirection::South, GuideDirection::North,
        settings_, declinationState_);
    return result;
}

} // namespace planetcapture
