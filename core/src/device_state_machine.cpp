#include "planetcapture/core/device_state_machine.hpp"

#include <stdexcept>
#include <string>

namespace planetcapture {

DeviceState DeviceStateMachine::state() const noexcept
{
    return state_;
}

bool DeviceStateMachine::canTransitionTo(DeviceState next) const noexcept
{
    if (next == state_) {
        return true;
    }

    switch (state_) {
    case DeviceState::Disconnected:
        return next == DeviceState::Connecting;
    case DeviceState::Connecting:
        return next == DeviceState::Idle || next == DeviceState::Error ||
               next == DeviceState::Disconnected;
    case DeviceState::Idle:
        return next == DeviceState::Streaming || next == DeviceState::Disconnected ||
               next == DeviceState::Error;
    case DeviceState::Streaming:
        return next == DeviceState::Recording || next == DeviceState::Idle ||
               next == DeviceState::Recovering || next == DeviceState::Error;
    case DeviceState::Recording:
        return next == DeviceState::Streaming || next == DeviceState::Recovering ||
               next == DeviceState::Error;
    case DeviceState::Recovering:
        return next == DeviceState::Streaming || next == DeviceState::Idle ||
               next == DeviceState::Disconnected || next == DeviceState::Error;
    case DeviceState::Error:
        return next == DeviceState::Connecting || next == DeviceState::Disconnected;
    }
    return false;
}

void DeviceStateMachine::transitionTo(DeviceState next)
{
    if (!canTransitionTo(next)) {
        throw std::logic_error(
            "Invalid device state transition from " + std::string(toString(state_)) +
            " to " + std::string(toString(next)));
    }
    state_ = next;
}

std::string_view toString(DeviceState state) noexcept
{
    switch (state) {
    case DeviceState::Disconnected:
        return "Disconnected";
    case DeviceState::Connecting:
        return "Connecting";
    case DeviceState::Idle:
        return "Idle";
    case DeviceState::Streaming:
        return "Streaming";
    case DeviceState::Recording:
        return "Recording";
    case DeviceState::Recovering:
        return "Recovering";
    case DeviceState::Error:
        return "Error";
    }
    return "Unknown";
}

} // namespace planetcapture

