#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace planetcapture {

struct FrameBufferPoolStatistics {
    std::size_t capacity{};
    std::size_t available{};
    std::size_t inUse{};
    std::uint64_t exhaustionCount{};
};

class FrameBufferPool {
public:
    FrameBufferPool(std::size_t bufferBytes, std::size_t capacity);

    [[nodiscard]] std::shared_ptr<std::vector<std::byte>> tryAcquire();
    [[nodiscard]] FrameBufferPoolStatistics statistics() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace planetcapture

