#pragma once

#include <string_view>

namespace planetcapture {

enum class DeviceState {
    Disconnected,
    Connecting,
    Idle,
    Streaming,
    Recording,
    Recovering,
    Error,
};

class DeviceStateMachine {
public:
    [[nodiscard]] DeviceState state() const noexcept;
    [[nodiscard]] bool canTransitionTo(DeviceState next) const noexcept;
    void transitionTo(DeviceState next);

private:
    DeviceState state_{DeviceState::Disconnected};
};

[[nodiscard]] std::string_view toString(DeviceState state) noexcept;

} // namespace planetcapture

