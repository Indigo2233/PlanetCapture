#pragma once

#include <chrono>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace planetcapture {

enum class SequenceAction {
    SelectFilter,
    Capture,
    CaptureFrames,
    CaptureMegabytes,
    Wait,
    MoveFocuser,
    CenterTarget,
    SlewCoordinates,
    SlewTarget,
    SetTracking,
    SetTrackingRate,
    ParkMount,
    UnparkMount,
    AbortMountSlew,
    SetExposure,
    SetGain,
    SetFrameRate,
    SetBinning,
    SetRoi,
    SetMaximumRoi,
    Dither,
    WaitDevice,
    WaitGuiding,
    WaitUntilTime,
    WaitAltitude,
    RequireSafe,
    Accessory,
    Parallel,
    UntilUtc,
    JumpBack,
    TriggerGate,
    BlockMarker,
};

struct SequenceStep {
    SequenceAction action{SequenceAction::Wait};
    std::string label;
    std::int64_t value{};
    std::chrono::milliseconds duration{};
    std::uint32_t maximumAttempts{1};
    std::array<std::int64_t, 4> arguments{};
    std::array<std::string, 4> textArguments{};
    std::vector<SequenceStep> children;
    std::size_t destination{};
};

using SequenceTriggerCounts = std::map<std::int64_t, std::int64_t>;
[[nodiscard]] std::optional<std::size_t> sequenceFlowDestination(
    const SequenceStep& step, std::size_t index, SequenceTriggerCounts& counts,
    std::chrono::system_clock::time_point now);

struct SequencePlan {
    std::vector<SequenceStep> steps;
    std::uint32_t cycles{1};
};

struct SequenceCallbacks {
    std::function<void(std::uint32_t)> selectFilter;
    std::function<void(std::chrono::milliseconds)> capture;
    std::function<void(std::uint64_t)> captureFrames;
    std::function<void(std::uint64_t)> captureMegabytes;
    std::function<void(std::chrono::milliseconds)> wait;
    std::function<void(std::int32_t)> moveFocuser;
    std::function<void()> centerTarget;
    std::function<void(const SequenceStep&)> controlMount;
    std::function<void(const SequenceStep&)> configureCamera;
    std::function<void(const SequenceStep&)> controlAccessory;
    std::function<void(double)> dither;
    std::function<void(const SequenceStep&)> waitForCondition;
    std::function<void(std::string_view, std::uint32_t, std::uint32_t)> progress;
};

struct SequenceResumePoint {
    std::uint32_t cycle{};
    std::size_t step{};
    std::uint64_t completedSteps{};
    std::uint32_t capturePart{1};
};

[[nodiscard]] SequenceResumePoint normalizeSequenceResumePoint(
    const SequencePlan& plan, std::uint64_t completedSteps,
    std::uint32_t capturePart = 1);

struct SequenceResult {
    bool completed{false};
    bool cancelled{false};
    std::uint64_t completedSteps{};
    std::string failedStep;
    std::string message;
};

class SequenceEngine {
public:
    [[nodiscard]] SequenceResult run(
        const SequencePlan& plan,
        const SequenceCallbacks& callbacks,
        std::stop_token stopToken = {}) const;
};

} // namespace planetcapture
