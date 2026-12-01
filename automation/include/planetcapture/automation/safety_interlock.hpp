#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace planetcapture {

enum class SafetyLevel { Unknown, Safe, Warning, Unsafe, Emergency };
enum class SafetyAction { StopRecording, StopGuiding, ParkMount, CloseCover, PowerOff };

enum class MeridianFlipMismatch {
    None,
    PastMeridianUnflipped,
    BeforeMeridianAlreadyFlipped,
    Unavailable,
};

// ASCOM SideOfPier is a pointing-state value: 0 is Normal (pierEast),
// 1 is BeyondThePole (pierWest). For the usual counterweights-down transit,
// pre-meridian expects 1 and post-meridian expects 0. This check intentionally
// applies a dead band because mounts can be configured with different limits.
[[nodiscard]] MeridianFlipMismatch evaluateMeridianFlipMismatch(
    double rightAscensionHours, double localSiderealHours,
    int ascomSideOfPier, double transitDeadBandHours = 0.10) noexcept;

struct SafetyObservation {
    std::string source;
    SafetyLevel level{SafetyLevel::Unknown};
    std::string reason;
    std::chrono::system_clock::time_point observedAt{std::chrono::system_clock::now()};
};

struct SafetySnapshot {
    SafetyLevel level{SafetyLevel::Unknown};
    bool latched{false};
    std::string reason;
    std::vector<SafetyAction> requiredActions;
};

class SafetyInterlock final {
public:
    void observe(SafetyObservation observation);
    [[nodiscard]] SafetySnapshot snapshot() const;
    [[nodiscard]] bool acknowledgeAndReset();
    void setShutdownOrder(std::vector<SafetyAction> actions);

private:
    std::map<std::string, SafetyObservation> observations_;
    SafetyLevel latchedLevel_{SafetyLevel::Unknown};
    std::string latchedReason_;
    std::vector<SafetyAction> shutdownOrder_{
        SafetyAction::StopRecording, SafetyAction::StopGuiding,
        SafetyAction::ParkMount, SafetyAction::CloseCover, SafetyAction::PowerOff};
};

} // namespace planetcapture
