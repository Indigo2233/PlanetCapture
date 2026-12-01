#include "planetcapture/automation/sequence_engine.hpp"

#include <algorithm>
#include <exception>
#include <future>
#include <stdexcept>
#include <thread>

namespace planetcapture {
namespace {

void cancellableWait(std::chrono::milliseconds duration, std::stop_token token)
{
    constexpr auto slice = std::chrono::milliseconds(25);
    auto remaining = duration;
    while (remaining.count() > 0 && !token.stop_requested()) {
        const auto delay = std::min(remaining, slice);
        std::this_thread::sleep_for(delay);
        remaining -= delay;
    }
}

void executeStep(
    const SequenceStep& step,
    const SequenceCallbacks& callbacks,
    std::stop_token token)
{
    switch (step.action) {
    case SequenceAction::Accessory:
        if (!callbacks.controlAccessory) throw std::logic_error("Missing accessory callback");
        callbacks.controlAccessory(step);
        break;
    case SequenceAction::Parallel: {
        std::vector<std::future<void>> pending;
        for (const auto& child : step.children) {
            pending.push_back(std::async(std::launch::async, [&callbacks, token, child] {
                if (!token.stop_requested()) executeStep(child, callbacks, token);
            }));
        }
        for (auto& task : pending) task.get();
        break;
    }
    case SequenceAction::TriggerGate:
    case SequenceAction::UntilUtc:
    case SequenceAction::JumpBack:
    case SequenceAction::BlockMarker:
        throw std::logic_error("Unexpected control flow instruction");
    case SequenceAction::SelectFilter:
        if (!callbacks.selectFilter) throw std::logic_error("Missing filter callback");
        callbacks.selectFilter(static_cast<std::uint32_t>(step.value));
        break;
    case SequenceAction::Capture:
        if (!callbacks.capture) throw std::logic_error("Missing capture callback");
        callbacks.capture(step.duration);
        break;
    case SequenceAction::CaptureFrames:
        if (!callbacks.captureFrames) {
            throw std::logic_error("Missing frame-limited capture callback");
        }
        callbacks.captureFrames(static_cast<std::uint64_t>(step.value));
        break;
    case SequenceAction::CaptureMegabytes:
        if (!callbacks.captureMegabytes) {
            throw std::logic_error("Missing size-limited capture callback");
        }
        callbacks.captureMegabytes(static_cast<std::uint64_t>(step.value));
        break;
    case SequenceAction::Wait:
        if (callbacks.wait) callbacks.wait(step.duration);
        else cancellableWait(step.duration, token);
        break;
    case SequenceAction::MoveFocuser:
        if (!callbacks.moveFocuser) throw std::logic_error("Missing focuser callback");
        callbacks.moveFocuser(static_cast<std::int32_t>(step.value));
        break;
    case SequenceAction::CenterTarget:
        if (!callbacks.centerTarget) throw std::logic_error("Missing centering callback");
        callbacks.centerTarget();
        break;
    case SequenceAction::SlewCoordinates:
    case SequenceAction::SlewTarget:
    case SequenceAction::SetTracking:
    case SequenceAction::SetTrackingRate:
    case SequenceAction::ParkMount:
    case SequenceAction::UnparkMount:
    case SequenceAction::AbortMountSlew:
        if (!callbacks.controlMount) throw std::logic_error("Missing mount callback");
        callbacks.controlMount(step);
        break;
    case SequenceAction::SetExposure:
    case SequenceAction::SetGain:
    case SequenceAction::SetFrameRate:
    case SequenceAction::SetBinning:
    case SequenceAction::SetRoi:
    case SequenceAction::SetMaximumRoi:
        if (!callbacks.configureCamera) {
            throw std::logic_error("Missing camera configuration callback");
        }
        callbacks.configureCamera(step);
        break;
    case SequenceAction::Dither:
        if (!callbacks.dither) throw std::logic_error("Missing dither callback");
        callbacks.dither(static_cast<double>(step.value) / 1000.0);
        break;
    case SequenceAction::WaitDevice:
    case SequenceAction::WaitGuiding:
    case SequenceAction::WaitUntilTime:
    case SequenceAction::WaitAltitude:
    case SequenceAction::RequireSafe:
        if (!callbacks.waitForCondition) {
            throw std::logic_error("Missing condition-wait callback");
        }
        callbacks.waitForCondition(step);
        break;
    }
}

} // namespace

std::optional<std::size_t> sequenceFlowDestination(
    const SequenceStep& step, std::size_t index, SequenceTriggerCounts& counts,
    std::chrono::system_clock::time_point now)
{
    switch (step.action) {
    case SequenceAction::UntilUtc:
        return std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count() >= step.value
            ? step.destination : index + 1;
    case SequenceAction::JumpBack: return step.destination;
    case SequenceAction::TriggerGate: {
        auto& count = counts[step.arguments[0]];
        count = (count + 1) % step.value;
        return count == 0 ? index + 1 : step.destination;
    }
    default: return {};
    }
}

SequenceResult SequenceEngine::run(
    const SequencePlan& plan,
    const SequenceCallbacks& callbacks,
    std::stop_token stopToken) const
{
    SequenceResult result;
    if (plan.cycles == 0 || plan.steps.empty()) {
        result.message = "Sequence plan is empty";
        return result;
    }

    SequenceTriggerCounts triggers;
    for (std::uint32_t cycle = 0; cycle < plan.cycles; ++cycle) {
        for (std::size_t index = 0; index < plan.steps.size();) {
            const auto& step = plan.steps[index];
            if (stopToken.stop_requested()) {
                result.cancelled = true;
                result.message = "Sequence cancelled";
                return result;
            }
            if (const auto next = sequenceFlowDestination(step, index, triggers, std::chrono::system_clock::now())) {
                index = *next;
                continue;
            }
            const auto attempts = std::max<std::uint32_t>(1, step.maximumAttempts);
            bool succeeded = false;
            std::string lastError;
            for (std::uint32_t attempt = 1; attempt <= attempts; ++attempt) {
                try {
                    if (callbacks.progress) {
                        callbacks.progress(step.label, cycle + 1, plan.cycles);
                    }
                    executeStep(step, callbacks, stopToken);
                    succeeded = true;
                    break;
                } catch (const std::exception& error) {
                    lastError = error.what();
                }
            }
            if (!succeeded) {
                result.failedStep = step.label;
                result.message = lastError.empty() ? "Sequence step failed" : lastError;
                return result;
            }
            if (stopToken.stop_requested()) {
                result.cancelled = true;
                result.message = "Sequence cancelled";
                return result;
            }
            ++index;
            ++result.completedSteps;
        }
    }
    result.completed = true;
    result.message = "Sequence completed";
    return result;
}

SequenceResumePoint normalizeSequenceResumePoint(
    const SequencePlan& plan, std::uint64_t completedSteps,
    std::uint32_t capturePart)
{
    if (plan.cycles == 0 || plan.steps.empty()) {
        throw std::invalid_argument("Cannot resume an empty sequence plan");
    }
    const auto totalSteps = static_cast<std::uint64_t>(plan.cycles) *
                            static_cast<std::uint64_t>(plan.steps.size());
    if (completedSteps > totalSteps) {
        throw std::out_of_range("Sequence resume point exceeds the plan");
    }
    SequenceResumePoint point;
    point.completedSteps = completedSteps;
    point.cycle = static_cast<std::uint32_t>(completedSteps / plan.steps.size());
    point.step = static_cast<std::size_t>(completedSteps % plan.steps.size());
    point.capturePart = std::max<std::uint32_t>(1, capturePart);
    return point;
}

} // namespace planetcapture
