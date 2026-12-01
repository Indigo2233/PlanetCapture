#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

namespace planetcapture {

enum class DeviceActionPhase {
    Idle,
    Queued,
    Running,
    Waiting,
    Completed,
    Failed,
    TimedOut,
    Cancelled,
};

[[nodiscard]] std::string_view deviceActionPhaseName(DeviceActionPhase phase) noexcept;
[[nodiscard]] bool isTerminal(DeviceActionPhase phase) noexcept;

struct DeviceActionSnapshot {
    std::uint64_t id{};
    DeviceActionPhase phase{DeviceActionPhase::Idle};
    std::string action;
    std::string completionCondition;
    std::string message;
    std::chrono::milliseconds timeout{};
    std::chrono::milliseconds elapsed{};
};

class DeviceActionStateMachine final {
public:
    using Clock = std::chrono::steady_clock;

    std::uint64_t begin(std::string action, std::chrono::milliseconds timeout,
                        Clock::time_point now = Clock::now());
    bool markRunning(std::uint64_t id);
    bool markWaiting(std::uint64_t id, std::string completionCondition);
    bool complete(std::uint64_t id, std::string message = {});
    bool fail(std::uint64_t id, std::string message);
    bool cancel(std::uint64_t id, std::string message = {});
    bool checkTimeout(Clock::time_point now = Clock::now());
    void reset();

    [[nodiscard]] DeviceActionSnapshot snapshot(
        Clock::time_point now = Clock::now()) const;
    [[nodiscard]] bool active() const;

private:
    bool transitionTerminal(std::uint64_t id, DeviceActionPhase phase,
                            std::string message);

    mutable std::mutex mutex_;
    std::uint64_t nextId_{};
    DeviceActionSnapshot state_;
    Clock::time_point startedAt_{};
};

} // namespace planetcapture
