#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

namespace planetcapture {

enum class SerColorId : std::uint32_t {
    Mono = 0,
    BayerRggb = 8,
    BayerGrbg = 9,
    BayerGbrg = 10,
    BayerBggr = 11,
    Rgb = 100,
    Bgr = 101,
};

struct SerFormat {
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint32_t pixelDepthPerPlane{8};
    SerColorId colorId{SerColorId::Mono};
    // Pixel byte order. The writer maps this to the SER ecosystem's de-facto
    // header convention (0=little-endian, 1=big-endian).
    bool littleEndianPixels{true};
};

struct SerMetadata {
    std::string observer;
    std::string instrument;
    std::string telescope;
    std::uint64_t startTimeLocal{};
    std::uint64_t startTimeUtc{};
};

class SerWriter {
public:
    SerWriter() = default;
    ~SerWriter();

    SerWriter(const SerWriter&) = delete;
    SerWriter& operator=(const SerWriter&) = delete;

    void open(
        const std::filesystem::path& path,
        const SerFormat& format,
        const SerMetadata& metadata = {});
    void appendFrame(std::span<const std::byte> frame, std::uint64_t timestamp = 0);
    void close();

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] std::uint32_t frameCount() const noexcept;
    [[nodiscard]] std::uint64_t expectedFrameBytes() const noexcept;

private:
    void writeHeader(const SerMetadata& metadata);
    void finalize();

    std::ofstream stream_;
    SerFormat format_;
    std::filesystem::path path_;
    std::vector<std::uint64_t> timestamps_;
    std::uint32_t frameCount_{};
    std::uint64_t frameBytes_{};
    bool finalized_{true};
};

} // namespace planetcapture
