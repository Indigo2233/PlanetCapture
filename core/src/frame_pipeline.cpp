#include "planetcapture/core/frame_pipeline.hpp"

#include <algorithm>
#include <condition_variable>
#include <stdexcept>
#include <utility>

namespace planetcapture {

FrameChannel::FrameChannel(
    std::string name,
    std::size_t capacity,
    OverflowPolicy overflowPolicy)
    : name_(std::move(name)), capacity_(capacity), overflowPolicy_(overflowPolicy)
{
    if (name_.empty()) {
        throw std::invalid_argument("Frame channel name must not be empty");
    }
    if (capacity_ == 0) {
        throw std::invalid_argument("Frame channel capacity must be non-zero");
    }
}

bool FrameChannel::publish(const Frame& frame)
{
    std::unique_lock lock(mutex_);
    if (closed_) {
        return false;
    }

    if (queue_.size() >= capacity_) {
        ++droppedFrames_;
        if (overflowPolicy_ == OverflowPolicy::DropNewest) {
            return false;
        }
        queue_.pop_front();
    }

    queue_.push_back(frame);
    ++acceptedFrames_;
    peakDepth_ = std::max(peakDepth_, queue_.size());
    lock.unlock();
    condition_.notify_one();
    return true;
}

std::optional<Frame> FrameChannel::tryPop()
{
    std::scoped_lock lock(mutex_);
    if (queue_.empty()) {
        return std::nullopt;
    }
    Frame result = std::move(queue_.front());
    queue_.pop_front();
    return result;
}

std::optional<Frame> FrameChannel::waitPopFor(std::chrono::milliseconds timeout)
{
    std::unique_lock lock(mutex_);
    condition_.wait_for(lock, timeout, [this] { return closed_ || !queue_.empty(); });
    if (queue_.empty()) {
        return std::nullopt;
    }
    Frame result = std::move(queue_.front());
    queue_.pop_front();
    return result;
}

void FrameChannel::close() noexcept
{
    {
        std::scoped_lock lock(mutex_);
        closed_ = true;
    }
    condition_.notify_all();
}

FrameChannelStatistics FrameChannel::statistics() const
{
    std::scoped_lock lock(mutex_);
    return {
        name_,
        capacity_,
        queue_.size(),
        peakDepth_,
        acceptedFrames_,
        droppedFrames_,
        closed_,
    };
}

std::shared_ptr<FrameChannel> FrameFanOut::subscribe(
    std::string name,
    std::size_t capacity,
    OverflowPolicy overflowPolicy)
{
    auto channel = std::make_shared<FrameChannel>(
        std::move(name), capacity, overflowPolicy);
    std::scoped_lock lock(mutex_);
    channels_.push_back(channel);
    return channel;
}

FrameFanOutPublishResult FrameFanOut::publish(Frame frame)
{
    std::vector<std::shared_ptr<FrameChannel>> activeChannels;
    {
        std::scoped_lock lock(mutex_);
        channels_.erase(
            std::remove_if(
                channels_.begin(),
                channels_.end(),
                [](const auto& channel) { return channel.expired(); }),
            channels_.end());
        activeChannels.reserve(channels_.size());
        for (const auto& channel : channels_) {
            if (auto active = channel.lock()) {
                activeChannels.push_back(std::move(active));
            }
        }
    }

    FrameFanOutPublishResult result;
    result.subscribers = activeChannels.size();
    for (const auto& channel : activeChannels) {
        if (channel->publish(frame)) {
            ++result.accepted;
        } else {
            ++result.dropped;
        }
    }
    return result;
}

void FrameFanOut::closeAll() noexcept
{
    std::vector<std::shared_ptr<FrameChannel>> activeChannels;
    {
        std::scoped_lock lock(mutex_);
        for (const auto& channel : channels_) {
            if (auto active = channel.lock()) {
                activeChannels.push_back(std::move(active));
            }
        }
        channels_.clear();
    }
    for (const auto& channel : activeChannels) {
        channel->close();
    }
}

} // namespace planetcapture

