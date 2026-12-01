#include "planetcapture/recording/ser_recovery.hpp"

#include <array>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace planetcapture {
namespace {

constexpr std::uint64_t kSerHeaderBytes = 178;
constexpr std::streamoff kByteOrderOffset = 22;
constexpr std::streamoff kFrameCountOffset = 38;

std::uint32_t readU32(std::istream& stream)
{
    std::array<unsigned char, 4> bytes{};
    stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
    if (!stream) {
        throw std::runtime_error("SER header is truncated");
    }
    return static_cast<std::uint32_t>(bytes[0]) |
           (static_cast<std::uint32_t>(bytes[1]) << 8U) |
           (static_cast<std::uint32_t>(bytes[2]) << 16U) |
           (static_cast<std::uint32_t>(bytes[3]) << 24U);
}

void writeU32(std::ostream& stream, std::uint32_t value)
{
    const std::array<unsigned char, 4> bytes{
        static_cast<unsigned char>(value & 0xFFU),
        static_cast<unsigned char>((value >> 8U) & 0xFFU),
        static_cast<unsigned char>((value >> 16U) & 0xFFU),
        static_cast<unsigned char>((value >> 24U) & 0xFFU),
    };
    stream.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

std::uint64_t frameBytes(const SerFormat& format)
{
    const std::uint64_t planes =
        format.colorId == SerColorId::Rgb || format.colorId == SerColorId::Bgr ? 3U : 1U;
    const std::uint64_t bytesPerPlane = (format.pixelDepthPerPlane + 7U) / 8U;
    if (format.width == 0 || format.height == 0 || bytesPerPlane == 0) {
        return 0;
    }
    return static_cast<std::uint64_t>(format.width) * format.height *
           planes * bytesPerPlane;
}

bool supportedColorId(std::uint32_t value)
{
    return value == static_cast<std::uint32_t>(SerColorId::Mono) ||
           value == static_cast<std::uint32_t>(SerColorId::BayerRggb) ||
           value == static_cast<std::uint32_t>(SerColorId::BayerGrbg) ||
           value == static_cast<std::uint32_t>(SerColorId::BayerGbrg) ||
           value == static_cast<std::uint32_t>(SerColorId::BayerBggr) ||
           value == static_cast<std::uint32_t>(SerColorId::Rgb) ||
           value == static_cast<std::uint32_t>(SerColorId::Bgr);
}

} // namespace

SerFileInspection inspectSerFile(const std::filesystem::path& path)
{
    SerFileInspection result;
    std::error_code error;
    const auto fileSize = std::filesystem::file_size(path, error);
    if (error) {
        result.message = "Unable to read SER file size: " + error.message();
        return result;
    }
    if (fileSize < kSerHeaderBytes) {
        result.message = "File is smaller than the SER header";
        return result;
    }

    try {
        std::ifstream stream(path, std::ios::binary);
        std::array<char, 14> identifier{};
        stream.read(identifier.data(), identifier.size());
        if (!stream || std::string(identifier.data(), identifier.size()) != "LUCAM-RECORDER") {
            result.message = "SER identifier is invalid";
            return result;
        }
        static_cast<void>(readU32(stream)); // LuID
        const auto colorId = readU32(stream);
        const auto littleEndian = readU32(stream);
        if (littleEndian > 1U) {
            result.message = "SER byte-order marker is invalid";
            return result;
        }
        result.format.width = readU32(stream);
        result.format.height = readU32(stream);
        result.format.pixelDepthPerPlane = readU32(stream);
        result.declaredFrames = readU32(stream);
        // Mainstream SER readers use the historical inverse of the published
        // LittleEndian flag: 0 means little-endian, 1 means big-endian.
        result.format.littleEndianPixels = littleEndian == 0;
        if (!supportedColorId(colorId)) {
            result.message = "SER color id is unsupported";
            return result;
        }
        result.format.colorId = static_cast<SerColorId>(colorId);
        const auto bytesPerFrame = frameBytes(result.format);
        if (bytesPerFrame == 0) {
            result.message = "SER dimensions or pixel depth are invalid";
            return result;
        }
        result.validHeader = true;

        const auto dataBytes = fileSize - kSerHeaderBytes;
        if (result.declaredFrames > 0) {
            const auto declaredPayload =
                static_cast<std::uint64_t>(result.declaredFrames) * bytesPerFrame;
            const auto withTimestamps = declaredPayload +
                                        static_cast<std::uint64_t>(result.declaredFrames) * 8U;
            result.hasTimestampTrailer = dataBytes == withTimestamps;
            result.finalized = dataBytes == declaredPayload || result.hasTimestampTrailer;
            result.recoverableFrames = result.declaredFrames;
            result.trailingPartialBytes = dataBytes > withTimestamps
                                              ? dataBytes - withTimestamps
                                              : 0;
            result.message = result.finalized
                                 ? "SER file is finalized"
                                 : "SER frame count does not match file size";
            return result;
        }

        result.recoverableFrames = dataBytes / bytesPerFrame;
        result.trailingPartialBytes = dataBytes % bytesPerFrame;
        result.message = result.recoverableFrames > 0
                             ? "Incomplete SER contains recoverable frames"
                             : "Incomplete SER contains no complete frames";
        return result;
    } catch (const std::exception& exception) {
        result.message = exception.what();
        return result;
    }
}

SerRepairResult repairIncompleteSerFile(const std::filesystem::path& path)
{
    const auto inspection = inspectSerFile(path);
    if (!inspection.validHeader) {
        return {false, 0, 0, inspection.message};
    }
    if (inspection.finalized || inspection.declaredFrames > 0) {
        return {false, inspection.declaredFrames, 0,
                inspection.finalized ? "SER file is already finalized"
                                     : "Refusing to alter inconsistent finalized SER"};
    }
    if (inspection.recoverableFrames == 0 ||
        inspection.recoverableFrames > std::numeric_limits<std::uint32_t>::max()) {
        return {false, 0, inspection.trailingPartialBytes,
                "No recoverable frame count can be written"};
    }

    const auto bytesPerFrame = frameBytes(inspection.format);
    const auto repairedSize = kSerHeaderBytes + inspection.recoverableFrames * bytesPerFrame;
    std::error_code error;
    std::filesystem::resize_file(path, repairedSize, error);
    if (error) {
        return {false, 0, inspection.trailingPartialBytes,
                "Unable to remove partial frame: " + error.message()};
    }

    std::fstream stream(path, std::ios::binary | std::ios::in | std::ios::out);
    if (!stream) {
        return {false, 0, inspection.trailingPartialBytes,
                "Unable to reopen SER for frame-count repair"};
    }
    stream.seekp(kFrameCountOffset, std::ios::beg);
    writeU32(stream, static_cast<std::uint32_t>(inspection.recoverableFrames));
    stream.flush();
    if (!stream) {
        return {false, 0, inspection.trailingPartialBytes,
                "Unable to write repaired SER frame count"};
    }
    return {true, static_cast<std::uint32_t>(inspection.recoverableFrames),
            inspection.trailingPartialBytes,
            "Recovered complete frames; timestamp trailer was unavailable"};
}

SerByteOrderRepairResult markSerPixelsLittleEndian(const std::filesystem::path& path)
{
    const auto inspection = inspectSerFile(path);
    if (!inspection.validHeader) {
        return {false, inspection.message};
    }
    if (inspection.format.littleEndianPixels) {
        return {false, "SER is already marked as little-endian"};
    }

    std::fstream stream(path, std::ios::binary | std::ios::in | std::ios::out);
    if (!stream) {
        return {false, "Unable to reopen SER byte-order marker for repair"};
    }
    stream.seekp(kByteOrderOffset, std::ios::beg);
    writeU32(stream, 0U);
    stream.flush();
    if (!stream) {
        return {false, "Unable to write the SER little-endian marker"};
    }
    return {true, "Marked little-endian without rewriting image frames"};
}

} // namespace planetcapture
