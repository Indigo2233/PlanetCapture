#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

namespace planetcapture {

struct FitsSequenceMetadata {
    std::string observer;
    std::string instrument;
    std::string telescope;
};

class FitsSequenceWriter final {
public:
    void open(const std::filesystem::path& basePath, std::uint32_t width,
              std::uint32_t height, PixelFormat pixelFormat,
              FitsSequenceMetadata metadata = {});
    void appendFrame(std::span<const std::byte> frame,
                     std::chrono::system_clock::time_point utc);
    void close() noexcept;

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] std::uint32_t frameCount() const noexcept;
    [[nodiscard]] std::uint64_t expectedFrameBytes() const noexcept;

private:
    std::filesystem::path framePath(std::uint32_t oneBasedIndex) const;

    std::filesystem::path basePath_;
    std::uint32_t width_{};
    std::uint32_t height_{};
    PixelFormat pixelFormat_{PixelFormat::Mono8};
    FitsSequenceMetadata metadata_;
    std::uint32_t frameCount_{};
    std::uint64_t frameBytes_{};
    bool open_{};
};

} // namespace planetcapture
