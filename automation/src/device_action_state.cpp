#include "planetcapture/automation/device_action_state.hpp"

#include <stdexcept>
#include <utility>

namespace planetcapture {

std::string_view deviceActionPhaseName(DeviceActionPhase phase) noexcept
{
    switch (phase) {
    case DeviceActionPhase::Idle: return "idle";
    case DeviceActionPhase::Queued: return "queued";
    case DeviceActionPhase::Running: return "running";
    case DeviceActionPhase::Waiting: return "waiting";
    case DeviceActionPhase::Completed: return "completed";
    case DeviceActionPhase::Failed: return "failed";
    case DeviceActionPhase::TimedOut: return "timed-out";
    case DeviceActionPhase::Cancelled: return "cancelled";
    }
    return "unknown";
}

bool isTerminal(DeviceActionPhase phase) noexcept
{
    return phase == DeviceActionPhase::Completed ||
           phase == DeviceActionPhase::Failed ||
           phase == DeviceActionPhase::TimedOut ||
           phase == DeviceActionPhase::Cancelled;
}

std::uint64_t DeviceActionStateMachine::begin(
    std::string action, std::chrono::milliseconds timeout, Clock::time_point now)
{
    if (action.empty()) throw std::invalid_argument("Device action name is empty");
    if (timeout <= std::chrono::milliseconds::zero()) {
        throw std::invalid_argument("Device action timeout must be positive");
    }
    std::scoped_lock lock(mutex_);
    if (state_.phase != DeviceActionPhase::Idle && !isTerminal(state_.phase)) {
        throw std::logic_error("A device action is already active");
    }
    state_ = {};
    state_.id = ++nextId_;
    state_.phase = DeviceActionPhase::Queued;
    state_.action = std::move(action);
    state_.timeout = timeout;
    startedAt_ = now;
    return state_.id;
}

bool DeviceActionStateMachine::markRunning(std::uint64_t id)
{
    std::scoped_lock lock(mutex_);
    if (state_.id != id || state_.phase != DeviceActionPhase::Queued) return false;
    state_.phase = DeviceActionPhase::Running;
    return true;
}

bool DeviceActionStateMachine::markWaiting(
    std::uint64_t id, std::string completionCondition)
{
    std::scoped_lock lock(mutex_);
    if (state_.id != id ||
        (state_.phase != DeviceActionPhase::Queued &&
         state_.phase != DeviceActionPhase::Running)) {
        return false;
    }
    state_.phase = DeviceActionPhase::Waiting;
    state_.completionCondition = std::move(completionCondition);
    return true;
}

bool DeviceActionStateMachine::complete(std::uint64_t id, std::string message)
{
    return transitionTerminal(id, DeviceActionPhase::Completed, std::move(message));
}

bool DeviceActionStateMachine::fail(std::uint64_t id, std::string message)
{
    return transitionTerminal(id, DeviceActionPhase::Failed, std::move(message));
}

bool DeviceActionStateMachine::cancel(std::uint64_t id, std::string message)
{
    if (message.empty()) message = "Device action cancelled";
    return transitionTerminal(id, DeviceActionPhase::Cancelled, std::move(message));
}

bool DeviceActionStateMachine::checkTimeout(Clock::time_point now)
{
    std::scoped_lock lock(mutex_);
    if (state_.phase == DeviceActionPhase::Idle || isTerminal(state_.phase) ||
        now - startedAt_ < state_.timeout) {
        return false;
    }
    state_.phase = DeviceActionPhase::TimedOut;
    state_.elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - startedAt_);
    state_.message = "Device action timed out";
    return true;
}

void DeviceActionStateMachine::reset()
{
    std::scoped_lock lock(mutex_);
    state_ = {};
    startedAt_ = {};
}

DeviceActionSnapshot DeviceActionStateMachine::snapshot(Clock::time_point now) const
{
    std::scoped_lock lock(mutex_);
    auto copy = state_;
    if (copy.phase != DeviceActionPhase::Idle && startedAt_ != Clock::time_point{}) {
        copy.elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - startedAt_);
    }
    return copy;
}

bool DeviceActionStateMachine::active() const
{
    std::scoped_lock lock(mutex_);
    return state_.phase != DeviceActionPhase::Idle && !isTerminal(state_.phase);
}

bool DeviceActionStateMachine::transitionTerminal(
    std::uint64_t id, DeviceActionPhase phase, std::string message)
{
    std::scoped_lock lock(mutex_);
    if (state_.id != id || state_.phase == DeviceActionPhase::Idle ||
        isTerminal(state_.phase)) {
        return false;
    }
    state_.phase = phase;
    state_.message = std::move(message);
    return true;
}

} // namespace planetcapture
