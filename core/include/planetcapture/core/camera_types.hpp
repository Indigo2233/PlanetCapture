#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace planetcapture {

enum class PixelFormat {
    Mono8,
    Mono16,
    Raw8,
    Raw16,
    Rgb24,
    Bgr24,
};

enum class BayerPattern {
    None,
    Rggb,
    Grbg,
    Gbrg,
    Bggr,
};

struct CameraDescriptor {
    std::string id;
    std::string displayName;
    std::string driverName;
};

struct IntegerRange {
    std::int64_t minimum{};
    std::int64_t maximum{};
    std::int64_t step{1};
    std::int64_t defaultValue{};
};

// A camera SDK can expose substantially more controls than the common
// exposure/gain pair.  Drivers report them in this neutral form so the UI can
// build a control panel from the connected camera's actual capabilities.
struct CameraControlDescriptor {
    std::int32_t id{};
    std::string key;
    std::string displayName;
    std::string description;
    IntegerRange range;
    std::string unit;
    double displayScale{1.0};
    std::int32_t displayDecimals{};
    bool automaticSupported{false};
    bool writable{true};
    bool visibleByDefault{false};
    // A momentary control is rendered as a button and invokes the SDK once;
    // it does not represent persistent camera state.
    bool momentary{false};
};

struct CameraControlValue {
    std::int32_t id{};
    std::int64_t value{};
    bool automatic{false};
};

struct RoiConstraints {
    std::uint32_t sensorWidth{};
    std::uint32_t sensorHeight{};
    std::uint32_t widthAlignment{1};
    std::uint32_t heightAlignment{1};
    std::uint32_t xAlignment{1};
    std::uint32_t yAlignment{1};
};

struct CameraCapabilities {
    IntegerRange exposureMicroseconds;
    IntegerRange gain;
    RoiConstraints roi;
    std::vector<PixelFormat> pixelFormats;
    std::vector<std::uint32_t> binningModes;
    BayerPattern bayerPattern{BayerPattern::None};
    // Native, unbinned sensor pixel pitch. Zero means the driver did not report it.
    double pixelSizeMicrometers{};
    bool supportsCooling{false};
    bool supportsUsbBandwidth{false};
};

struct Roi {
    std::uint32_t x{};
    std::uint32_t y{};
    std::uint32_t width{};
    std::uint32_t height{};
};

struct CameraSettings {
    std::int64_t exposureMicroseconds{10'000};
    std::int64_t gain{100};
    Roi roi{0, 0, 640, 480};
    std::uint32_t binning{1};
    PixelFormat pixelFormat{PixelFormat::Mono8};
    double requestedFramesPerSecond{30.0};
};

struct FrameDescriptor {
    std::uint64_t sequence{};
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint32_t strideBytes{};
    PixelFormat pixelFormat{PixelFormat::Mono8};
    BayerPattern bayerPattern{BayerPattern::None};
    std::chrono::steady_clock::time_point receivedAt;
    std::chrono::system_clock::time_point utcReceivedAt;
    std::chrono::nanoseconds timestampUncertainty{};
    std::string timestampSource{"System clock"};
    bool timestampExternallySynchronized{false};
};

struct Frame {
    FrameDescriptor descriptor;
    std::shared_ptr<std::vector<std::byte>> data;

    [[nodiscard]] std::size_t sizeBytes() const noexcept
    {
        return data ? data->size() : 0;
    }
};

[[nodiscard]] constexpr std::uint32_t bytesPerPixel(PixelFormat format) noexcept
{
    switch (format) {
    case PixelFormat::Mono8:
    case PixelFormat::Raw8:
        return 1;
    case PixelFormat::Mono16:
    case PixelFormat::Raw16:
        return 2;
    case PixelFormat::Rgb24:
    case PixelFormat::Bgr24:
        return 3;
    }
    return 0;
}

} // namespace planetcapture
