#include "planetcapture/drivers/simulator_camera_driver.hpp"

#include "planetcapture/core/frame_buffer_pool.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstring>
#include <fstream>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace planetcapture {
namespace {

constexpr std::string_view kSimulatorId = "simulator-0";
constexpr std::uint64_t kSerHeaderBytes = 178;

std::uint32_t readU32(std::istream& stream)
{
    std::array<unsigned char, 4> bytes{};
    stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
    if (!stream) {
        throw std::runtime_error("Unexpected end of playback file");
    }
    return static_cast<std::uint32_t>(bytes[0]) |
        (static_cast<std::uint32_t>(bytes[1]) << 8U) |
        (static_cast<std::uint32_t>(bytes[2]) << 16U) |
        (static_cast<std::uint32_t>(bytes[3]) << 24U);
}

std::uint64_t readU64(std::istream& stream)
{
    const auto low = readU32(stream);
    const auto high = readU32(stream);
    return static_cast<std::uint64_t>(low) |
        (static_cast<std::uint64_t>(high) << 32U);
}

std::string readFixedAscii(std::istream& stream, std::size_t length)
{
    std::string text(length, '\0');
    stream.read(text.data(), static_cast<std::streamsize>(length));
    if (!stream) {
        throw std::runtime_error("Unexpected end of playback header");
    }
    const auto end = text.find('\0');
    text.resize(end == std::string::npos ? text.size() : end);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\0')) {
        text.pop_back();
    }
    return text;
}

std::string readAviInfoText(std::istream& stream, std::uint64_t offset,
                            std::uint32_t length)
{
    // AVI INFO strings are conventionally ANSI/UTF-8 byte strings terminated
    // by NUL.  Keep the original bytes so the UI can display UTF-8 metadata
    // written by PlanetCapture and most current capture applications.
    const auto boundedLength = std::min<std::uint32_t>(length, 16U * 1024U);
    std::string text(boundedLength, '\0');
    stream.seekg(static_cast<std::streamoff>(offset));
    stream.read(text.data(), static_cast<std::streamsize>(boundedLength));
    if (!stream) {
        stream.clear();
        return {};
    }
    const auto nul = text.find('\0');
    text.resize(nul == std::string::npos ? text.size() : nul);
    while (!text.empty() &&
           (text.back() == ' ' || text.back() == '\r' || text.back() == '\n' ||
            text.back() == '\t')) {
        text.pop_back();
    }
    return text;
}

std::string lowerExtension(const std::filesystem::path& path)
{
    auto result = path.extension().string();
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char value) {
        return static_cast<char>(std::tolower(value));
    });
    return result;
}

PixelFormat serPixelFormat(std::uint32_t colorId, std::uint32_t pixelDepth)
{
    const bool sixteenBit = pixelDepth > 8;
    switch (colorId) {
    case 0:
        return sixteenBit ? PixelFormat::Mono16 : PixelFormat::Mono8;
    case 8:
    case 9:
    case 10:
    case 11:
        return sixteenBit ? PixelFormat::Raw16 : PixelFormat::Raw8;
    case 100:
        if (sixteenBit) {
            throw std::runtime_error("48-bit RGB SER playback is not supported");
        }
        return PixelFormat::Rgb24;
    case 101:
        if (sixteenBit) {
            throw std::runtime_error("48-bit BGR SER playback is not supported");
        }
        return PixelFormat::Bgr24;
    default:
        throw std::runtime_error("Unsupported SER color format");
    }
}

BayerPattern serBayerPattern(std::uint32_t colorId)
{
    switch (colorId) {
    case 8: return BayerPattern::Rggb;
    case 9: return BayerPattern::Grbg;
    case 10: return BayerPattern::Gbrg;
    case 11: return BayerPattern::Bggr;
    default: return BayerPattern::None;
    }
}

std::uint32_t alignDown(std::uint32_t value, std::uint32_t alignment)
{
    return alignment == 0 ? value : value - (value % alignment);
}

bool contains(const std::vector<PixelFormat>& values, PixelFormat value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

bool contains(const std::vector<std::uint32_t>& values, std::uint32_t value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

} // namespace

struct SimulatorPlaybackClip {
    SimulatorPlaybackInfo info;
    std::vector<std::uint64_t> frameOffsets;
    std::vector<std::uint32_t> frameSizes;
    std::uint32_t storedStride{};
    bool bottomUp{};
};

namespace {

std::shared_ptr<SimulatorPlaybackClip> loadSerClip(
    const std::filesystem::path& path)
{
    auto stream = std::ifstream(path, std::ios::binary);
    if (!stream) {
        throw std::runtime_error("Unable to open SER playback file");
    }
    const auto magic = readFixedAscii(stream, 14);
    if (magic != "LUCAM-RECORDER") {
        throw std::runtime_error("The selected file is not a SER recording");
    }
    static_cast<void>(readU32(stream)); // LuID / file id
    const auto colorId = readU32(stream);
    const auto littleEndian = readU32(stream);
    const auto width = readU32(stream);
    const auto height = readU32(stream);
    const auto pixelDepth = readU32(stream);
    const auto headerFrameCount = readU32(stream);
    if (width == 0 || height == 0 || headerFrameCount == 0) {
        throw std::runtime_error("SER header reports an empty recording");
    }
    if (littleEndian > 1) {
        throw std::runtime_error("Invalid SER byte-order field");
    }

    auto clip = std::make_shared<SimulatorPlaybackClip>();
    clip->info.path = path;
    clip->info.container = "SER";
    clip->info.width = width;
    clip->info.height = height;
    clip->info.frameCount = headerFrameCount;
    clip->info.pixelFormat = serPixelFormat(colorId, pixelDepth);
    clip->info.bayerPattern = serBayerPattern(colorId);
    clip->info.observer = readFixedAscii(stream, 40);
    clip->info.instrument = readFixedAscii(stream, 40);
    clip->info.telescope = readFixedAscii(stream, 40);
    static_cast<void>(readU64(stream));
    const auto utcTicks = readU64(stream);

    const auto frameBytes = static_cast<std::uint64_t>(width) * height *
        bytesPerPixel(clip->info.pixelFormat);
    std::error_code sizeError;
    const auto fileBytes = std::filesystem::file_size(path, sizeError);
    if (sizeError || fileBytes < kSerHeaderBytes + frameBytes) {
        throw std::runtime_error("SER recording is truncated");
    }
    const auto availableFrames = static_cast<std::uint32_t>(std::min<std::uint64_t>(
        headerFrameCount, (fileBytes - kSerHeaderBytes) / frameBytes));
    if (availableFrames == 0) {
        throw std::runtime_error("SER recording contains no complete frame");
    }
    clip->info.frameCount = availableFrames;
    clip->storedStride = width * bytesPerPixel(clip->info.pixelFormat);
    clip->frameOffsets.reserve(availableFrames);
    clip->frameSizes.reserve(availableFrames);
    for (std::uint32_t index = 0; index < availableFrames; ++index) {
        clip->frameOffsets.push_back(kSerHeaderBytes + frameBytes * index);
        clip->frameSizes.push_back(static_cast<std::uint32_t>(frameBytes));
    }

    // SER timestamps are 100 ns ticks since 0001-01-01.  The difference is
    // sufficient to recover the playback cadence without imposing a timezone.
    const auto trailerOffset = kSerHeaderBytes + frameBytes * availableFrames;
    if (fileBytes >= trailerOffset + static_cast<std::uint64_t>(availableFrames) * 8U &&
        availableFrames > 1) {
        stream.seekg(static_cast<std::streamoff>(trailerOffset));
        const auto first = readU64(stream);
        stream.seekg(static_cast<std::streamoff>(trailerOffset +
            static_cast<std::uint64_t>(availableFrames - 1U) * 8U));
        const auto last = readU64(stream);
        if (last > first) {
            clip->info.framesPerSecond = std::clamp(
                static_cast<double>(availableFrames - 1U) * 10'000'000.0 /
                    static_cast<double>(last - first),
                0.01, 1000.0);
        }
    }
    // Convert the SER epoch only when the value is plausible.  Unix epoch is
    // 621355968000000000 ticks after year 1.
    constexpr std::uint64_t unixEpochTicks = 621'355'968'000'000'000ULL;
    if (utcTicks > unixEpochTicks) {
        const auto sinceUnix = std::chrono::nanoseconds((utcTicks - unixEpochTicks) * 100ULL);
        clip->info.startedAtUtc = std::chrono::system_clock::time_point(
            std::chrono::duration_cast<std::chrono::system_clock::duration>(sinceUnix));
    }
    return clip;
}

void parseAviRange(std::ifstream& stream, std::uint64_t begin, std::uint64_t end,
                   SimulatorPlaybackClip& clip, int depth)
{
    if (depth > 8) {
        throw std::runtime_error("AVI chunk nesting is invalid");
    }
    auto position = begin;
    while (position + 8U <= end) {
        stream.seekg(static_cast<std::streamoff>(position));
        std::array<char, 4> id{};
        stream.read(id.data(), id.size());
        if (!stream) {
            break;
        }
        const auto size = readU32(stream);
        const auto dataOffset = position + 8U;
        const auto chunkEnd = dataOffset + size;
        if (chunkEnd > end || chunkEnd < dataOffset) {
            break;
        }
        const auto chunkId = std::string(id.data(), id.size());
        if ((chunkId == "RIFF" || chunkId == "LIST") && size >= 4U) {
            parseAviRange(stream, dataOffset + 4U, chunkEnd, clip, depth + 1);
        } else if (chunkId == "avih" && size >= 40U) {
            stream.seekg(static_cast<std::streamoff>(dataOffset));
            const auto microsecondsPerFrame = readU32(stream);
            stream.seekg(static_cast<std::streamoff>(dataOffset + 16U));
            const auto totalFrames = readU32(stream);
            stream.seekg(static_cast<std::streamoff>(dataOffset + 32U));
            clip.info.width = readU32(stream);
            clip.info.height = readU32(stream);
            clip.info.frameCount = totalFrames;
            if (microsecondsPerFrame > 0) {
                clip.info.framesPerSecond = std::clamp(
                    1'000'000.0 / microsecondsPerFrame, 0.01, 1000.0);
            }
        } else if (chunkId == "strf" && size >= 40U) {
            stream.seekg(static_cast<std::streamoff>(dataOffset + 4U));
            const auto width = readU32(stream);
            const auto signedHeight = static_cast<std::int32_t>(readU32(stream));
            stream.seekg(static_cast<std::streamoff>(dataOffset + 14U));
            std::array<unsigned char, 2> bitCountBytes{};
            stream.read(reinterpret_cast<char*>(bitCountBytes.data()), 2);
            const auto bitCount = static_cast<std::uint16_t>(bitCountBytes[0]) |
                (static_cast<std::uint16_t>(bitCountBytes[1]) << 8U);
            const auto compression = readU32(stream);
            if (compression != 0U) {
                throw std::runtime_error("Compressed AVI playback is not supported yet");
            }
            clip.info.width = width;
            clip.info.height = static_cast<std::uint32_t>(
                signedHeight < 0 ? -static_cast<std::int64_t>(signedHeight) : signedHeight);
            clip.bottomUp = signedHeight > 0;
            if (bitCount == 8U) {
                clip.info.pixelFormat = PixelFormat::Mono8;
            } else if (bitCount == 24U) {
                clip.info.pixelFormat = PixelFormat::Bgr24;
            } else {
                throw std::runtime_error("Only 8-bit mono and 24-bit AVI playback is supported");
            }
            clip.storedStride = ((clip.info.width * (bitCount / 8U)) + 3U) & ~3U;
        } else if (chunkId == "00db" || chunkId == "00dc") {
            clip.frameOffsets.push_back(dataOffset);
            clip.frameSizes.push_back(size);
        } else if (chunkId == "IART") {
            clip.info.observer = readAviInfoText(stream, dataOffset, size);
        } else if (chunkId == "INAM") {
            clip.info.instrument = readAviInfoText(stream, dataOffset, size);
        } else if (chunkId == "ICMT") {
            clip.info.telescope = readAviInfoText(stream, dataOffset, size);
        }
        position = chunkEnd + (size & 1U);
    }
}

std::shared_ptr<SimulatorPlaybackClip> loadAviClip(
    const std::filesystem::path& path)
{
    auto stream = std::ifstream(path, std::ios::binary);
    if (!stream) {
        throw std::runtime_error("Unable to open AVI playback file");
    }
    std::array<char, 12> header{};
    stream.read(header.data(), header.size());
    if (!stream || std::string_view(header.data(), 4) != "RIFF" ||
        std::string_view(header.data() + 8, 4) != "AVI ") {
        throw std::runtime_error("The selected file is not an AVI recording");
    }
    std::error_code sizeError;
    const auto fileBytes = std::filesystem::file_size(path, sizeError);
    if (sizeError || fileBytes < 12U) {
        throw std::runtime_error("AVI recording is truncated");
    }
    auto clip = std::make_shared<SimulatorPlaybackClip>();
    clip->info.path = path;
    clip->info.container = "AVI";
    parseAviRange(stream, 12U, fileBytes, *clip, 0);
    if (clip->info.width == 0 || clip->info.height == 0 || clip->frameOffsets.empty()) {
        throw std::runtime_error("AVI recording has no supported video frames");
    }
    clip->info.frameCount = static_cast<std::uint32_t>(std::min<std::size_t>(
        clip->frameOffsets.size(), std::numeric_limits<std::uint32_t>::max()));
    clip->frameOffsets.resize(clip->info.frameCount);
    clip->frameSizes.resize(clip->info.frameCount);
    if (clip->storedStride == 0) {
        clip->storedStride = ((clip->info.width *
            bytesPerPixel(clip->info.pixelFormat)) + 3U) & ~3U;
    }
    return clip;
}

std::shared_ptr<SimulatorPlaybackClip> loadPlaybackClip(
    const std::filesystem::path& path)
{
    const auto extension = lowerExtension(path);
    if (extension == ".ser") {
        return loadSerClip(path);
    }
    if (extension == ".avi") {
        return loadAviClip(path);
    }
    throw std::runtime_error("Only SER and uncompressed AVI recordings are supported");
}

bool readPlaybackFrame(const SimulatorPlaybackClip& clip,
                       std::uint32_t frameIndex, const CameraSettings& settings,
                       std::vector<std::byte>& output)
{
    if (frameIndex >= clip.frameOffsets.size()) {
        return false;
    }
    auto stream = std::ifstream(clip.info.path, std::ios::binary);
    if (!stream) {
        return false;
    }
    const auto sourceBytesPerPixel = bytesPerPixel(clip.info.pixelFormat);
    const auto sourceStride = clip.info.container == "AVI"
        ? clip.storedStride
        : clip.info.width * sourceBytesPerPixel;
    const auto expectedStoredBytes = static_cast<std::uint64_t>(sourceStride) * clip.info.height;
    if (clip.frameSizes[frameIndex] < expectedStoredBytes) {
        return false;
    }
    std::vector<std::byte> stored(static_cast<std::size_t>(expectedStoredBytes));
    stream.seekg(static_cast<std::streamoff>(clip.frameOffsets[frameIndex]));
    stream.read(reinterpret_cast<char*>(stored.data()),
                static_cast<std::streamsize>(stored.size()));
    if (!stream) {
        return false;
    }

    const auto outputStride = settings.roi.width * sourceBytesPerPixel;
    if (output.size() != static_cast<std::size_t>(outputStride) * settings.roi.height) {
        return false;
    }
    for (std::uint32_t y = 0; y < settings.roi.height; ++y) {
        const auto sourceY = clip.bottomUp
            ? clip.info.height - 1U - (settings.roi.y + y)
            : settings.roi.y + y;
        const auto sourceOffset = static_cast<std::size_t>(sourceY) * sourceStride +
            static_cast<std::size_t>(settings.roi.x) * sourceBytesPerPixel;
        const auto destinationOffset = static_cast<std::size_t>(y) * outputStride;
        std::memcpy(output.data() + destinationOffset,
                    stored.data() + sourceOffset, outputStride);
    }
    return true;
}

} // namespace

SimulatorCameraDriver::SimulatorCameraDriver()
    : capabilities_(makeCapabilities())
{
    controls_ = {
        {0, "gain", "Gain", "Sensor analog gain", {0, 600, 1, 100}, "", 1.0, 0,
         true, true, true},
        {1, "exposure", "Exposure", "Exposure duration", {32, 60'000'000, 1, 10'000},
         "ms", 0.001, 3, true, true, true},
        {2, "gamma", "Gamma", "Camera-side gamma correction", {1, 100, 1, 50}, "",
         1.0, 0, false, true, true},
        {3, "white_balance_red", "WRed", "Red channel white balance", {1, 100, 1, 52},
         "", 1.0, 0, true, true, true},
        {4, "white_balance_blue", "WBlue", "Blue channel white balance", {1, 100, 1, 95},
         "", 1.0, 0, true, true, true},
        {5, "offset", "BlackLevel", "Sensor black-level offset", {0, 255, 1, 10}, "",
         1.0, 0, false, true, true},
        {6, "usb_bandwidth", "USB Limit", "USB transfer bandwidth", {40, 100, 1, 80}, "%",
         1.0, 0, false, true, true},
        {8, "temperature", "Temperature", "Current sensor temperature", {-500, 800, 1, 207},
         "°C", 0.1, 1, false, false, true},
        {15, "cooler_power", "Cooler Power", "Current cooler power", {0, 100, 1, 0}, "%",
         1.0, 0, false, false, false},
        {16, "target_temperature", "TargetTemp", "Cooling target temperature", {-40, 30, 1, 0},
         "°C", 1.0, 0, false, true, true},
        {17, "cooler_enabled", "Cooler", "Enable the camera cooler", {0, 1, 1, 0}, "",
         1.0, 0, false, true, false},
    };
    for (const auto& control : controls_) {
        controlValues_.emplace(
            control.id,
            CameraControlValue{control.id, control.range.defaultValue, false});
    }
}

SimulatorCameraDriver::~SimulatorCameraDriver()
{
    disconnect();
}

std::vector<CameraDescriptor> SimulatorCameraDriver::enumerate() const
{
    std::scoped_lock lock(mutex_);
    if (playback_) {
        const auto fileName = playback_->info.path.filename().u8string();
        return {{std::string(kSimulatorId),
                 "Playback: " + std::string(fileName.begin(), fileName.end()),
                 playback_->info.instrument.empty()
                     ? "SER/AVI Playback"
                     : playback_->info.instrument}};
    }
    return {{std::string(kSimulatorId), "PlanetCapture Simulator", "Built-in Simulator"}};
}

void SimulatorCameraDriver::connect(std::string_view cameraId)
{
    if (cameraId != kSimulatorId) {
        throw std::invalid_argument("Unknown simulator camera id");
    }
    std::scoped_lock lock(mutex_);
    connected_ = true;
}

void SimulatorCameraDriver::disconnect() noexcept
{
    stopStreaming();
    std::scoped_lock lock(mutex_);
    connected_ = false;
}

bool SimulatorCameraDriver::isConnected() const noexcept
{
    std::scoped_lock lock(mutex_);
    return connected_;
}

CameraCapabilities SimulatorCameraDriver::capabilities() const
{
    std::scoped_lock lock(mutex_);
    return capabilities_;
}

CameraSettings SimulatorCameraDriver::settings() const
{
    std::scoped_lock lock(mutex_);
    return settings_;
}

CameraSettings SimulatorCameraDriver::applySettings(const CameraSettings& requested)
{
    std::scoped_lock lock(mutex_);
    if (!connected_) {
        throw std::logic_error("Cannot configure a disconnected camera");
    }
    if (streaming_) {
        throw std::logic_error("Stop the stream before changing simulator frame layout");
    }
    settings_ = validateSettings(requested, capabilities_);
    controlValues_.at(0).value = settings_.gain;
    controlValues_.at(1).value = settings_.exposureMicroseconds;
    return settings_;
}

std::vector<CameraControlDescriptor> SimulatorCameraDriver::cameraControls() const
{
    return controls_;
}

CameraControlValue SimulatorCameraDriver::cameraControl(std::int32_t id) const
{
    std::scoped_lock lock(mutex_);
    if (!connected_) {
        throw std::logic_error("Cannot read a disconnected simulator camera");
    }
    const auto value = controlValues_.find(id);
    if (value == controlValues_.end()) {
        throw std::invalid_argument("Unknown simulator camera control");
    }
    return value->second;
}

CameraControlValue SimulatorCameraDriver::setCameraControl(
    std::int32_t id, std::int64_t value, bool automatic)
{
    std::scoped_lock lock(mutex_);
    if (!connected_) {
        throw std::logic_error("Cannot configure a disconnected simulator camera");
    }
    const auto descriptor = std::find_if(
        controls_.begin(), controls_.end(),
        [id](const CameraControlDescriptor& item) { return item.id == id; });
    if (descriptor == controls_.end()) {
        throw std::invalid_argument("Unknown simulator camera control");
    }
    if (!descriptor->writable) {
        throw std::logic_error("Simulator camera control is read-only");
    }
    auto& accepted = controlValues_.at(id);
    accepted.value = std::clamp(value, descriptor->range.minimum, descriptor->range.maximum);
    accepted.automatic = descriptor->automaticSupported && automatic;
    if (descriptor->key == "gain") {
        settings_.gain = accepted.value;
    } else if (descriptor->key == "exposure") {
        settings_.exposureMicroseconds = accepted.value;
    }
    return accepted;
}

void SimulatorCameraDriver::startStreaming(FrameSink sink)
{
    if (!sink) {
        throw std::invalid_argument("Frame sink must be callable");
    }

    CameraSettings streamSettings;
    std::shared_ptr<const SimulatorPlaybackClip> playback;
    {
        std::scoped_lock lock(mutex_);
        if (!connected_) {
            throw std::logic_error("Cannot stream from a disconnected camera");
        }
        if (streaming_.exchange(true)) {
            throw std::logic_error("Simulator is already streaming");
        }
        streamSettings = settings_;
        playback = playback_;
    }

    const auto frameBytes =
        static_cast<std::size_t>(streamSettings.roi.width) * streamSettings.roi.height *
        bytesPerPixel(streamSettings.pixelFormat);
    // Preview, analysis and recording retain frames independently. Keep a
    // small guaranteed reserve even for a full-frame image near the budget.
    const auto poolCapacity = std::clamp<std::size_t>(
        frameBytes == 0 ? 6 : frameBufferBudgetBytes_.load() / frameBytes, 6, 65'536);
    auto framePool = std::make_shared<FrameBufferPool>(frameBytes, poolCapacity);
    droppedFramesNoBuffer_.store(0);

    try {
        worker_ = std::jthread(
            [this, streamSettings, playback, framePool, sink = std::move(sink)](
                std::stop_token stopToken) mutable {
            const auto frameInterval = std::chrono::duration<double>(
                1.0 / streamSettings.requestedFramesPerSecond);
            auto nextFrameAt = std::chrono::steady_clock::now();
            std::uint64_t sequence = 0;

            try {
                while (!stopToken.stop_requested()) {
                    Frame frame;
                    frame.descriptor.sequence = sequence++;
                    frame.descriptor.width = streamSettings.roi.width;
                    frame.descriptor.height = streamSettings.roi.height;
                    frame.descriptor.pixelFormat = streamSettings.pixelFormat;
                    frame.descriptor.bayerPattern =
                        playback
                            ? playback->info.bayerPattern
                            : ((streamSettings.pixelFormat == PixelFormat::Raw8 ||
                                streamSettings.pixelFormat == PixelFormat::Raw16)
                                   ? BayerPattern::Rggb
                                   : BayerPattern::None);
                    frame.descriptor.strideBytes =
                        frame.descriptor.width * bytesPerPixel(frame.descriptor.pixelFormat);
                    frame.descriptor.receivedAt = std::chrono::steady_clock::now();
                    frame.descriptor.utcReceivedAt = std::chrono::system_clock::now();
                    frame.data = framePool->tryAcquire();
                    if (!frame.data) {
                        ++droppedFramesNoBuffer_;
                        nextFrameAt +=
                            std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                frameInterval);
                        std::this_thread::sleep_until(nextFrameAt);
                        continue;
                    }
                    if (playback) {
                        const auto playbackIndex = static_cast<std::uint32_t>(
                            frame.descriptor.sequence % playback->info.frameCount);
                        if (playback->info.startedAtUtc.time_since_epoch().count() > 0 &&
                            playback->info.framesPerSecond > 0.0) {
                            const auto recordedOffset = std::chrono::duration<double>(
                                playbackIndex / playback->info.framesPerSecond);
                            frame.descriptor.utcReceivedAt = playback->info.startedAtUtc +
                                std::chrono::duration_cast<
                                    std::chrono::system_clock::duration>(recordedOffset);
                        }
                        if (!readPlaybackFrame(*playback, playbackIndex,
                                               streamSettings, *frame.data)) {
                            throw std::runtime_error("Unable to decode playback frame");
                        }
                    } else {
                        fillTestPattern(frame);
                    }
                    sink(std::move(frame));

                    if (playback && !playbackLoop_.load() &&
                        sequence >= playback->info.frameCount) {
                        break;
                    }

                    nextFrameAt +=
                        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                            frameInterval);
                    std::this_thread::sleep_until(nextFrameAt);
                }
            } catch (...) {
                // A production driver will surface this through its diagnostics channel.
                // The simulator must never terminate the process because a consumer failed.
            }
            streaming_.store(false);
        });
    } catch (...) {
        streaming_.store(false);
        throw;
    }
}

void SimulatorCameraDriver::stopStreaming() noexcept
{
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
    streaming_.store(false);
}

bool SimulatorCameraDriver::isStreaming() const noexcept
{
    return streaming_.load();
}

CameraDriverStatistics SimulatorCameraDriver::statistics() const
{
    CameraDriverStatistics result;
    result.framesDroppedByDriver = droppedFramesNoBuffer_.load();
    return result;
}

void SimulatorCameraDriver::setFrameBufferBudgetBytes(std::size_t bytes) noexcept
{
    frameBufferBudgetBytes_.store(std::max<std::size_t>(bytes, 4U * 1024U * 1024U));
}

std::size_t SimulatorCameraDriver::frameBufferBudgetBytes() const noexcept
{
    return frameBufferBudgetBytes_.load();
}

std::uint64_t SimulatorCameraDriver::droppedFramesNoBuffer() const noexcept
{
    return droppedFramesNoBuffer_.load();
}

void SimulatorCameraDriver::loadPlaybackFile(const std::filesystem::path& path)
{
    {
        std::scoped_lock lock(mutex_);
        if (connected_ || streaming_) {
            throw std::logic_error("Disconnect the simulator before loading a playback file");
        }
    }

    auto loaded = loadPlaybackClip(path);
    auto playbackCapabilities = makeCapabilities();
    playbackCapabilities.roi = {
        loaded->info.width, loaded->info.height, 1, 1, 1, 1};
    playbackCapabilities.pixelFormats = {loaded->info.pixelFormat};
    playbackCapabilities.binningModes = {1};
    playbackCapabilities.bayerPattern = loaded->info.bayerPattern;
    // SER and AVI headers do not define detector pixel pitch.  Zero keeps the
    // UI from presenting a fabricated value.
    playbackCapabilities.pixelSizeMicrometers = 0.0;
    playbackCapabilities.supportsCooling = false;
    playbackCapabilities.supportsUsbBandwidth = false;

    CameraSettings playbackSettings;
    playbackSettings.roi = {0, 0, loaded->info.width, loaded->info.height};
    playbackSettings.binning = 1;
    playbackSettings.pixelFormat = loaded->info.pixelFormat;
    playbackSettings.requestedFramesPerSecond = loaded->info.framesPerSecond;

    std::scoped_lock lock(mutex_);
    playback_ = std::move(loaded);
    capabilities_ = std::move(playbackCapabilities);
    settings_ = playbackSettings;
}

void SimulatorCameraDriver::clearPlaybackFile()
{
    std::scoped_lock lock(mutex_);
    if (connected_ || streaming_) {
        throw std::logic_error("Disconnect the simulator before clearing playback");
    }
    playback_.reset();
    capabilities_ = makeCapabilities();
    settings_ = CameraSettings{};
}

std::optional<SimulatorPlaybackInfo> SimulatorCameraDriver::playbackInfo() const
{
    std::scoped_lock lock(mutex_);
    if (!playback_) {
        return std::nullopt;
    }
    return playback_->info;
}

bool SimulatorCameraDriver::hasPlaybackFile() const noexcept
{
    std::scoped_lock lock(mutex_);
    return static_cast<bool>(playback_);
}

void SimulatorCameraDriver::setPlaybackLoop(bool enabled) noexcept
{
    playbackLoop_.store(enabled);
}

bool SimulatorCameraDriver::playbackLoop() const noexcept
{
    return playbackLoop_.load();
}

CameraCapabilities SimulatorCameraDriver::makeCapabilities()
{
    CameraCapabilities result;
    result.exposureMicroseconds = {32, 60'000'000, 1, 10'000};
    result.gain = {0, 600, 1, 100};
    result.roi = {1920, 1080, 8, 2, 2, 2};
    result.pixelFormats = {
        PixelFormat::Mono8,
        PixelFormat::Mono16,
        PixelFormat::Raw8,
        PixelFormat::Raw16,
        PixelFormat::Rgb24,
        PixelFormat::Bgr24,
    };
    result.binningModes = {1, 2};
    result.bayerPattern = BayerPattern::Rggb;
    result.pixelSizeMicrometers = 3.75;
    result.supportsCooling = true;
    result.supportsUsbBandwidth = true;
    return result;
}

CameraSettings SimulatorCameraDriver::validateSettings(
    const CameraSettings& requested,
    const CameraCapabilities& capabilities)
{
    CameraSettings result = requested;
    result.exposureMicroseconds = std::clamp(
        result.exposureMicroseconds,
        capabilities.exposureMicroseconds.minimum,
        capabilities.exposureMicroseconds.maximum);
    result.gain = std::clamp(
        result.gain,
        capabilities.gain.minimum,
        capabilities.gain.maximum);

    if (!contains(capabilities.pixelFormats, result.pixelFormat)) {
        throw std::invalid_argument("Unsupported simulator pixel format");
    }
    if (!contains(capabilities.binningModes, result.binning)) {
        throw std::invalid_argument("Unsupported simulator binning mode");
    }
    if (!std::isfinite(result.requestedFramesPerSecond) ||
        result.requestedFramesPerSecond <= 0.0 ||
        result.requestedFramesPerSecond > 1000.0) {
        throw std::invalid_argument("Requested frame rate must be in (0, 1000]");
    }

    result.roi.x = alignDown(result.roi.x, capabilities.roi.xAlignment);
    result.roi.y = alignDown(result.roi.y, capabilities.roi.yAlignment);
    result.roi.width = alignDown(result.roi.width, capabilities.roi.widthAlignment);
    result.roi.height = alignDown(result.roi.height, capabilities.roi.heightAlignment);

    if (result.roi.width == 0 || result.roi.height == 0 ||
        result.roi.x + result.roi.width > capabilities.roi.sensorWidth ||
        result.roi.y + result.roi.height > capabilities.roi.sensorHeight) {
        throw std::invalid_argument("Simulator ROI is empty or outside the sensor");
    }
    return result;
}

void SimulatorCameraDriver::fillTestPattern(Frame& frame)
{
    if (!frame.data) {
        return;
    }

    const auto width = frame.descriptor.width;
    const auto height = frame.descriptor.height;
    const auto pixelBytes = bytesPerPixel(frame.descriptor.pixelFormat);
    const auto movingX = static_cast<std::uint32_t>(
        frame.descriptor.sequence % std::max<std::uint32_t>(1, width));
    const auto movingY = height / 2;

    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto dx = static_cast<std::int64_t>(x) - movingX;
            const auto dy = static_cast<std::int64_t>(y) - movingY;
            const bool inDisc = dx * dx + dy * dy < 30LL * 30LL;
            const auto level = static_cast<std::uint8_t>(
                inDisc ? 235 : ((x + y + frame.descriptor.sequence) % 64));
            const auto offset =
                (static_cast<std::size_t>(y) * width + x) * pixelBytes;

            if (frame.descriptor.pixelFormat == PixelFormat::Mono16 ||
                frame.descriptor.pixelFormat == PixelFormat::Raw16) {
                const std::uint16_t value = static_cast<std::uint16_t>(level) * 257U;
                (*frame.data)[offset] = static_cast<std::byte>(value & 0xFFU);
                (*frame.data)[offset + 1] = static_cast<std::byte>((value >> 8U) & 0xFFU);
            } else if (pixelBytes == 3) {
                (*frame.data)[offset] = static_cast<std::byte>(level);
                (*frame.data)[offset + 1] = static_cast<std::byte>(level / 2U);
                (*frame.data)[offset + 2] = static_cast<std::byte>(255U - level);
            } else {
                (*frame.data)[offset] = static_cast<std::byte>(level);
            }
        }
    }
}

} // namespace planetcapture
