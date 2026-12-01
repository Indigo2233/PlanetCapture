#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <vector>

namespace planetcapture {

class AviWriter final {
public:
    AviWriter() = default;
    ~AviWriter();
    AviWriter(const AviWriter&) = delete;
    AviWriter& operator=(const AviWriter&) = delete;

    void open(const std::filesystem::path& path, std::uint32_t width,
              std::uint32_t height, PixelFormat pixelFormat, double framesPerSecond);
    void appendFrame(std::span<const std::byte> frame);
    void close();

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] std::uint32_t frameCount() const noexcept;
    [[nodiscard]] std::uint64_t expectedFrameBytes() const noexcept;

private:
    struct IndexEntry { std::uint32_t offset{}; std::uint32_t size{}; };
    void finalize();

    std::ofstream stream_;
    std::filesystem::path path_;
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::uint32_t bytesPerPixel_{};
    std::uint32_t rowBytes_{};
    std::uint32_t storedRowBytes_{};
    std::uint32_t imageBytes_{};
    std::uint64_t frameBytes_{};
    std::uint32_t frameCount_{};
    bool swapRgb_{};
    std::streampos riffSizeOffset_{};
    std::streampos mainFrameCountOffset_{};
    std::streampos streamFrameCountOffset_{};
    std::streampos moviListStart_{};
    std::streampos moviSizeOffset_{};
    std::vector<IndexEntry> index_;
    bool finalized_{true};
};

} // namespace planetcapture
