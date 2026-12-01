#include "planetcapture/automation/safety_interlock.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace planetcapture {

MeridianFlipMismatch evaluateMeridianFlipMismatch(
    double rightAscensionHours, double localSiderealHours,
    int ascomSideOfPier, double transitDeadBandHours) noexcept
{
    if (!std::isfinite(rightAscensionHours) ||
        !std::isfinite(localSiderealHours) ||
        !std::isfinite(transitDeadBandHours) ||
        rightAscensionHours < 0.0 || rightAscensionHours >= 24.0 ||
        localSiderealHours < 0.0 || localSiderealHours >= 24.0 ||
        transitDeadBandHours < 0.0 || transitDeadBandHours >= 12.0 ||
        (ascomSideOfPier != 0 && ascomSideOfPier != 1)) {
        return MeridianFlipMismatch::Unavailable;
    }
    const double hourAngleHours = std::remainder(
        localSiderealHours - rightAscensionHours, 24.0);
    // ASCOM deliberately defines SideOfPier as a pointing state, not the
    // literal physical side named by the enum.  At a normal German-equatorial
    // transit, a target east of the meridian is reached through the pole
    // (pierWest/1); after the flip, a target west of the meridian is in the
    // normal state (pierEast/0).  Therefore a post-meridian pierWest state is
    // the late/unflipped case, while a pre-meridian pierEast state is the
    // premature-flip case.
    if (hourAngleHours > transitDeadBandHours && ascomSideOfPier == 1)
        return MeridianFlipMismatch::PastMeridianUnflipped;
    if (hourAngleHours < -transitDeadBandHours && ascomSideOfPier == 0)
        return MeridianFlipMismatch::BeforeMeridianAlreadyFlipped;
    return MeridianFlipMismatch::None;
}

void SafetyInterlock::observe(SafetyObservation observation)
{
    if (observation.source.empty()) {
        throw std::invalid_argument("Safety observation source is empty");
    }
    const auto level = observation.level;
    const auto reason = observation.reason;
    observations_[observation.source] = std::move(observation);
    if (level >= SafetyLevel::Unsafe && level > latchedLevel_) {
        latchedLevel_ = level;
        latchedReason_ = reason;
    } else if (level >= SafetyLevel::Unsafe && latchedReason_.empty()) {
        latchedReason_ = reason;
    }
}

SafetySnapshot SafetyInterlock::snapshot() const
{
    SafetySnapshot result;
    result.level = latchedLevel_;
    for (const auto& [source, observation] : observations_) {
        static_cast<void>(source);
        result.level = std::max(result.level, observation.level);
        if (result.reason.empty() && observation.level == result.level) {
            result.reason = observation.reason;
        }
    }
    if (!latchedReason_.empty()) result.reason = latchedReason_;
    result.latched = latchedLevel_ >= SafetyLevel::Unsafe;
    if (result.level >= SafetyLevel::Unsafe) result.requiredActions = shutdownOrder_;
    return result;
}

bool SafetyInterlock::acknowledgeAndReset()
{
    const bool allSafe = std::ranges::all_of(
        observations_, [](const auto& item) {
            return item.second.level == SafetyLevel::Safe;
        });
    if (!allSafe) return false;
    latchedLevel_ = observations_.empty() ? SafetyLevel::Unknown : SafetyLevel::Safe;
    latchedReason_.clear();
    return true;
}

void SafetyInterlock::setShutdownOrder(std::vector<SafetyAction> actions)
{
    if (actions.empty()) throw std::invalid_argument("Safety shutdown order is empty");
    shutdownOrder_ = std::move(actions);
}

} // namespace planetcapture
