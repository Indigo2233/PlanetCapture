#include "planetcapture/recording/ser_writer.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace planetcapture {
namespace {

constexpr std::streamoff kFrameCountOffset = 38;
constexpr std::size_t kSerHeaderSize = 178;

template <typename T>
void writeLittleEndian(std::ostream& stream, T value)
{
    static_assert(std::is_unsigned_v<T>);
    std::array<char, sizeof(T)> bytes{};
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        bytes[index] = static_cast<char>((value >> (index * 8U)) & 0xFFU);
    }
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

void writeFixedAscii(std::ostream& stream, std::string_view value, std::size_t size)
{
    std::vector<char> field(size, '\0');
    const auto count = std::min(value.size(), size);
    std::copy_n(value.data(), count, field.data());
    stream.write(field.data(), static_cast<std::streamsize>(field.size()));
}

std::uint32_t channelCount(SerColorId colorId)
{
    return colorId == SerColorId::Rgb || colorId == SerColorId::Bgr ? 3U : 1U;
}

void ensureStreamGood(const std::ostream& stream, std::string_view operation)
{
    if (!stream.good()) {
        throw std::runtime_error("SER write failed while " + std::string(operation));
    }
}

} // namespace

SerWriter::~SerWriter()
{
    try {
        close();
    } catch (...) {
        // Destructors cannot report I/O errors. Explicit close() is required for reliable capture.
    }
}

void SerWriter::open(
    const std::filesystem::path& path,
    const SerFormat& format,
    const SerMetadata& metadata)
{
    if (isOpen()) {
        throw std::logic_error("SER writer is already open");
    }
    if (format.width == 0 || format.height == 0) {
        throw std::invalid_argument("SER dimensions must be non-zero");
    }
    if (format.pixelDepthPerPlane == 0 || format.pixelDepthPerPlane > 16) {
        throw std::invalid_argument("SER pixel depth must be in [1, 16]");
    }
    if (std::filesystem::exists(path)) {
        throw std::runtime_error(
            "Refusing to overwrite existing SER file: " + path.filename().string());
    }

    const std::uint64_t bytesPerPlane = format.pixelDepthPerPlane <= 8 ? 1U : 2U;
    const std::uint64_t channels = channelCount(format.colorId);
    const std::uint64_t pixels =
        static_cast<std::uint64_t>(format.width) * format.height;
    if (pixels > std::numeric_limits<std::uint64_t>::max() / bytesPerPlane / channels) {
        throw std::overflow_error("SER frame size overflow");
    }

    path_ = path;
    format_ = format;
    frameBytes_ = pixels * bytesPerPlane * channels;
    frameCount_ = 0;
    timestamps_.clear();
    finalized_ = false;

    stream_.open(path, std::ios::binary | std::ios::out | std::ios::trunc);
    if (!stream_.is_open()) {
        finalized_ = true;
        throw std::runtime_error("Unable to create SER file: " + path.filename().string());
    }

    try {
        writeHeader(metadata);
    } catch (...) {
        stream_.close();
        finalized_ = true;
        throw;
    }
}

void SerWriter::appendFrame(std::span<const std::byte> frame, std::uint64_t timestamp)
{
    if (!isOpen() || finalized_) {
        throw std::logic_error("SER writer is not open");
    }
    if (frame.size() != frameBytes_) {
        throw std::invalid_argument("Frame byte count does not match SER format");
    }
    if (frameCount_ == std::numeric_limits<std::uint32_t>::max()) {
        throw std::overflow_error("SER frame count exceeds the 32-bit format limit");
    }

    stream_.write(
        reinterpret_cast<const char*>(frame.data()),
        static_cast<std::streamsize>(frame.size()));
    ensureStreamGood(stream_, "writing frame data");
    timestamps_.push_back(timestamp);
    ++frameCount_;
}

void SerWriter::close()
{
    if (!stream_.is_open()) {
        return;
    }
    if (!finalized_) {
        finalize();
    }
    stream_.close();
    if (stream_.fail()) {
        throw std::runtime_error(
            "Failed to close SER file: " + path_.filename().string());
    }
}

bool SerWriter::isOpen() const noexcept
{
    return stream_.is_open();
}

std::uint32_t SerWriter::frameCount() const noexcept
{
    return frameCount_;
}

std::uint64_t SerWriter::expectedFrameBytes() const noexcept
{
    return frameBytes_;
}

void SerWriter::writeHeader(const SerMetadata& metadata)
{
    writeFixedAscii(stream_, "LUCAM-RECORDER", 14);
    writeLittleEndian<std::uint32_t>(stream_, 0);
    writeLittleEndian(stream_, static_cast<std::uint32_t>(format_.colorId));
    // The published SER v3 document names this field LittleEndian and says
    // 1=little-endian.  PIPP, AutoStakkert, Siril and the rest of the established
    // SER ecosystem implement the historical inverse convention instead:
    // 0=little-endian and 1=big-endian.  Interoperability has to follow that
    // de-facto convention; otherwise every 16-bit sample is byte-swapped by
    // those applications while 8-bit recordings appear unaffected.
    writeLittleEndian<std::uint32_t>(stream_, format_.littleEndianPixels ? 0U : 1U);
    writeLittleEndian(stream_, format_.width);
    writeLittleEndian(stream_, format_.height);
    writeLittleEndian(stream_, format_.pixelDepthPerPlane);
    writeLittleEndian<std::uint32_t>(stream_, 0);
    writeFixedAscii(stream_, metadata.observer, 40);
    writeFixedAscii(stream_, metadata.instrument, 40);
    writeFixedAscii(stream_, metadata.telescope, 40);
    writeLittleEndian(stream_, metadata.startTimeLocal);
    writeLittleEndian(stream_, metadata.startTimeUtc);
    ensureStreamGood(stream_, "writing header");

    if (stream_.tellp() != static_cast<std::streampos>(kSerHeaderSize)) {
        throw std::logic_error("Internal error: SER header is not 178 bytes");
    }
}

void SerWriter::finalize()
{
    for (const auto timestamp : timestamps_) {
        writeLittleEndian(stream_, timestamp);
    }
    ensureStreamGood(stream_, "writing timestamp trailer");

    stream_.seekp(kFrameCountOffset, std::ios::beg);
    writeLittleEndian(stream_, frameCount_);
    stream_.flush();
    ensureStreamGood(stream_, "finalizing header");
    finalized_ = true;
}

} // namespace planetcapture
