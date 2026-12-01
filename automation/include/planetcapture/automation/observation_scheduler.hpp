#pragma once

#include <chrono>
#include <string>

namespace planetcapture {

struct ObservationConstraints {
    std::chrono::system_clock::time_point earliestUtc{};
    std::chrono::system_clock::time_point latestUtc{};
    double minimumTargetAltitude{-90.0};
    double maximumSunAltitude{90.0};
    double maximumMoonAltitude{90.0};
    double minimumMinutesToMeridianFlip{};
    bool requireManualConfirmation{false};
};

struct ObservationSample {
    std::chrono::system_clock::time_point utc;
    double targetAltitude{};
    double sunAltitude{};
    double moonAltitude{};
    double minutesToMeridianFlip{};
    bool manuallyConfirmed{false};
};

enum class ScheduleDecision { Ready, Waiting, NeedsConfirmation, Blocked, Expired };

struct ScheduleEvaluation {
    ScheduleDecision decision{ScheduleDecision::Blocked};
    std::string reason;
};

[[nodiscard]] ScheduleEvaluation evaluateObservationWindow(
    const ObservationConstraints& constraints, const ObservationSample& sample);

} // namespace planetcapture
