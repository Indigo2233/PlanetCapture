#include "planetcapture/automation/observation_scheduler.hpp"

#include <cmath>

namespace planetcapture {

ScheduleEvaluation evaluateObservationWindow(
    const ObservationConstraints& constraints, const ObservationSample& sample)
{
    if (!std::isfinite(sample.targetAltitude) || !std::isfinite(sample.sunAltitude) ||
        !std::isfinite(sample.moonAltitude) ||
        !std::isfinite(sample.minutesToMeridianFlip)) {
        return {ScheduleDecision::Blocked, "Scheduler input is not finite"};
    }
    if (constraints.latestUtc != std::chrono::system_clock::time_point{} &&
        sample.utc > constraints.latestUtc) {
        return {ScheduleDecision::Expired, "Observation window has ended"};
    }
    if (constraints.earliestUtc != std::chrono::system_clock::time_point{} &&
        sample.utc < constraints.earliestUtc) {
        return {ScheduleDecision::Waiting, "Waiting for observation start time"};
    }
    if (sample.targetAltitude < constraints.minimumTargetAltitude) {
        return {ScheduleDecision::Waiting, "Target altitude is below the limit"};
    }
    if (sample.sunAltitude > constraints.maximumSunAltitude) {
        return {ScheduleDecision::Waiting, "Sun altitude is above the limit"};
    }
    if (sample.moonAltitude > constraints.maximumMoonAltitude) {
        return {ScheduleDecision::Waiting, "Moon altitude is above the limit"};
    }
    if (sample.minutesToMeridianFlip < constraints.minimumMinutesToMeridianFlip) {
        return {ScheduleDecision::Blocked, "Meridian flip safety window is too short"};
    }
    if (constraints.requireManualConfirmation && !sample.manuallyConfirmed) {
        return {ScheduleDecision::NeedsConfirmation, "Manual confirmation is required"};
    }
    return {ScheduleDecision::Ready, "Observation constraints are satisfied"};
}

} // namespace planetcapture
