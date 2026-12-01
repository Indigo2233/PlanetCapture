#include "planetcapture/core/frame_buffer_pool.hpp"

#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace planetcapture {

struct FrameBufferPool::State {
    mutable std::mutex mutex;
    std::vector<std::unique_ptr<std::vector<std::byte>>> available;
    std::size_t bufferBytes{};
    std::size_t capacity{};
    std::size_t allocated{};
    std::uint64_t exhaustionCount{};
};

FrameBufferPool::FrameBufferPool(std::size_t bufferBytes, std::size_t capacity)
    : state_(std::make_shared<State>())
{
    if (bufferBytes == 0) {
        throw std::invalid_argument("Frame buffer size must be non-zero");
    }
    if (capacity == 0) {
        throw std::invalid_argument("Frame buffer pool capacity must be non-zero");
    }

    state_->capacity = capacity;
    state_->bufferBytes = bufferBytes;
    state_->available.reserve(capacity);
}

std::shared_ptr<std::vector<std::byte>> FrameBufferPool::tryAcquire()
{
    std::unique_ptr<std::vector<std::byte>> buffer;
    {
        std::scoped_lock lock(state_->mutex);
        if (!state_->available.empty()) {
            buffer = std::move(state_->available.back());
            state_->available.pop_back();
        } else if (state_->allocated < state_->capacity) {
            buffer = std::make_unique<std::vector<std::byte>>(state_->bufferBytes);
            ++state_->allocated;
        } else {
            ++state_->exhaustionCount;
            return {};
        }
    }

    auto* rawBuffer = buffer.release();
    return std::shared_ptr<std::vector<std::byte>>(
        rawBuffer,
        [state = state_](std::vector<std::byte>* returned) {
            std::unique_ptr<std::vector<std::byte>> owner(returned);
            std::scoped_lock lock(state->mutex);
            // Drivers may shrink a delivered frame to its actual payload. Restore
            // the SDK buffer extent before that allocation is reused.
            owner->resize(state->bufferBytes);
            state->available.push_back(std::move(owner));
        });
}

FrameBufferPoolStatistics FrameBufferPool::statistics() const
{
    std::scoped_lock lock(state_->mutex);
    const auto inUse = state_->allocated - state_->available.size();
    return {
        state_->capacity,
        state_->capacity - inUse,
        inUse,
        state_->exhaustionCount,
    };
}

} // namespace planetcapture
