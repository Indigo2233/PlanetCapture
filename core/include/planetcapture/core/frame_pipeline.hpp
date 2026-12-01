#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace planetcapture {

enum class OverflowPolicy {
    DropNewest,
    DropOldest,
};

struct FrameChannelStatistics {
    std::string name;
    std::size_t capacity{};
    std::size_t depth{};
    std::size_t peakDepth{};
    std::uint64_t acceptedFrames{};
    std::uint64_t droppedFrames{};
    bool closed{false};
};

class FrameChannel {
public:
    FrameChannel(std::string name, std::size_t capacity, OverflowPolicy overflowPolicy);

    FrameChannel(const FrameChannel&) = delete;
    FrameChannel& operator=(const FrameChannel&) = delete;

    [[nodiscard]] bool publish(const Frame& frame);
    [[nodiscard]] std::optional<Frame> tryPop();
    [[nodiscard]] std::optional<Frame> waitPopFor(std::chrono::milliseconds timeout);
    void close() noexcept;
    [[nodiscard]] FrameChannelStatistics statistics() const;

private:
    std::string name_;
    std::size_t capacity_{};
    OverflowPolicy overflowPolicy_{OverflowPolicy::DropNewest};
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    std::deque<Frame> queue_;
    std::size_t peakDepth_{};
    std::uint64_t acceptedFrames_{};
    std::uint64_t droppedFrames_{};
    bool closed_{false};
};

struct FrameFanOutPublishResult {
    std::size_t subscribers{};
    std::size_t accepted{};
    std::size_t dropped{};
};

class FrameFanOut {
public:
    [[nodiscard]] std::shared_ptr<FrameChannel> subscribe(
        std::string name,
        std::size_t capacity,
        OverflowPolicy overflowPolicy);
    [[nodiscard]] FrameFanOutPublishResult publish(Frame frame);
    void closeAll() noexcept;

private:
    mutable std::mutex mutex_;
    std::vector<std::weak_ptr<FrameChannel>> channels_;
};

} // namespace planetcapture
