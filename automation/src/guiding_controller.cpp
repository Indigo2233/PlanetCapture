#include "planetcapture/automation/guiding_controller.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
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

void GuideDriftPath::start(GuideDriftPattern pattern, double radius, double speed,
                          double horizontalRoom, double verticalRoom)
{
    pattern_ = pattern;
    radius_ = std::max(0., radius);
    if (pattern != GuideDriftPattern::Vertical)
        radius_ = std::min(radius_, std::max(0., horizontalRoom));
    if (pattern != GuideDriftPattern::Horizontal)
        radius_ = std::min(radius_, std::max(0., verticalRoom));
    speed_ = std::max(0., speed);
    distance_ = 0.;
    pause();
}

double GuideDriftPath::periodSeconds() const
{
    if (speed_ <= 0.) return 0.;
    double length = 4. * radius_;
    if (pattern_ == GuideDriftPattern::Circle) length = 2. * std::numbers::pi * radius_;
    if (pattern_ == GuideDriftPattern::Diamond) length *= std::sqrt(2.);
    return length / speed_;
}

void GuideDriftPath::advance(Clock::time_point sampleTime, double maximumGapSeconds)
{
    if (lastSample_ && sampleTime > *lastSample_) {
        const double dt = std::chrono::duration<double>(sampleTime - *lastSample_).count();
        if (dt <= maximumGapSeconds && radius_ > 0.) {
            distance_ += dt * speed_;
            const double lap = periodSeconds() * speed_;
            if (lap > 0. && distance_ >= radius_ + lap)
                distance_ = radius_ + std::fmod(distance_ - radius_, lap);
        }
    }
    lastSample_ = sampleTime;
}

std::pair<double, double> GuideDriftPath::offset() const
{
    if (radius_ <= 0.) return {};
    if (pattern_ == GuideDriftPattern::Horizontal || pattern_ == GuideDriftPattern::Vertical) {
        const double along = radius_ - std::abs(std::fmod(distance_ + radius_, 4. * radius_) - 2. * radius_);
        return pattern_ == GuideDriftPattern::Horizontal ? std::pair{along, 0.} : std::pair{0., along};
    }
    // Enter the periodic path radially so enabling drift never jumps to its rim.
    if (distance_ < radius_) return {distance_, 0.};
    const double along = (distance_ - radius_) / radius_;
    if (pattern_ == GuideDriftPattern::Circle)
        return {radius_ * std::cos(along), radius_ * std::sin(along)};
    constexpr std::pair<double,double> vertices[]{{1,0},{0,1},{-1,0},{0,-1},{1,0}};
    const double edge = std::fmod(along / std::sqrt(2.), 4.);
    const auto i = static_cast<int>(edge);
    const double f = edge - i;
    return {radius_ * std::lerp(vertices[i].first, vertices[i+1].first, f),
            radius_ * std::lerp(vertices[i].second, vertices[i+1].second, f)};
}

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
