#include "planetcapture/recording/fits_sequence_writer.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace planetcapture {
namespace {

std::string card(std::string key, std::string value = {}, std::string comment = {})
{
    key.resize(8, ' ');
    std::string result = std::move(key);
    if (!value.empty()) result += "= " + value;
    if (!comment.empty()) result += " / " + comment;
    result.resize(80, ' ');
    if (result.size() > 80) result.resize(80);
    return result;
}

std::string fitsString(const std::string& value)
{
    std::string escaped;
    escaped.reserve(value.size());
    for (const char character : value) {
        escaped += character == '\'' ? "''" : std::string(1, character);
    }
    return "'" + escaped + "'";
}

std::string fitsScalar(std::string value)
{
    constexpr std::size_t fieldWidth = 20;
    if (value.size() < fieldWidth) value.insert(0, fieldWidth - value.size(), ' ');
    return value;
}

std::string fitsDate(std::chrono::system_clock::time_point utc)
{
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
        utc.time_since_epoch());
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(milliseconds);
    const auto fraction = milliseconds - seconds;
    const auto value = std::chrono::system_clock::to_time_t(
        std::chrono::system_clock::time_point(seconds));
    std::tm brokenDown{};
#ifdef _WIN32
    gmtime_s(&brokenDown, &value);
#else
    gmtime_r(&value, &brokenDown);
#endif
    std::ostringstream output;
    output << std::put_time(&brokenDown, "%Y-%m-%dT%H:%M:%S") << '.'
           << std::setfill('0') << std::setw(3) << fraction.count();
    return output.str();
}

void writePadding(std::ostream& output, std::uint64_t bytes, char fill)
{
    const auto padding = static_cast<std::size_t>((2880 - bytes % 2880) % 2880);
    std::vector<char> buffer(padding, fill);
    output.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
}

} // namespace

void FitsSequenceWriter::open(
    const std::filesystem::path& basePath, std::uint32_t width,
    std::uint32_t height, PixelFormat pixelFormat, FitsSequenceMetadata metadata)
{
    if (open_) throw std::logic_error("FITS sequence writer is already open");
    if (width == 0 || height == 0) throw std::invalid_argument("FITS dimensions are zero");
    if (pixelFormat != PixelFormat::Mono8 && pixelFormat != PixelFormat::Raw8 &&
        pixelFormat != PixelFormat::Mono16 && pixelFormat != PixelFormat::Raw16) {
        throw std::invalid_argument("FITS sequence currently supports mono/raw 8/16-bit frames");
    }
    basePath_ = basePath;
    width_ = width;
    height_ = height;
    pixelFormat_ = pixelFormat;
    metadata_ = std::move(metadata);
    frameCount_ = 0;
    frameBytes_ = static_cast<std::uint64_t>(width) * height * bytesPerPixel(pixelFormat);
    open_ = true;
}

void FitsSequenceWriter::appendFrame(
    std::span<const std::byte> frame, std::chrono::system_clock::time_point utc)
{
    if (!open_) throw std::logic_error("FITS sequence writer is not open");
    if (frame.size() != frameBytes_) throw std::invalid_argument("FITS frame size mismatch");
    const auto path = framePath(frameCount_ + 1);
    if (std::filesystem::exists(path)) {
        throw std::runtime_error("Refusing to overwrite existing FITS frame");
    }
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) throw std::runtime_error("Unable to create FITS frame");
    const bool sixteenBit = pixelFormat_ == PixelFormat::Mono16 ||
                            pixelFormat_ == PixelFormat::Raw16;
    std::string header;
    header += card("SIMPLE", fitsScalar("T"), "conforms to FITS standard");
    header += card("BITPIX", fitsScalar(sixteenBit ? "16" : "8"));
    header += card("NAXIS", fitsScalar("2"));
    header += card("NAXIS1", fitsScalar(std::to_string(width_)));
    header += card("NAXIS2", fitsScalar(std::to_string(height_)));
    header += card("EXTEND", fitsScalar("T"));
    if (sixteenBit) {
        header += card("BZERO", fitsScalar("32768"));
        header += card("BSCALE", fitsScalar("1"));
    }
    header += card("DATE-OBS", fitsString(fitsDate(utc)));
    if (!metadata_.observer.empty()) header += card("OBSERVER", fitsString(metadata_.observer));
    if (!metadata_.instrument.empty()) header += card("INSTRUME", fitsString(metadata_.instrument));
    if (!metadata_.telescope.empty()) header += card("TELESCOP", fitsString(metadata_.telescope));
    header += card("END");
    output.write(header.data(), static_cast<std::streamsize>(header.size()));
    writePadding(output, header.size(), ' ');
    if (!sixteenBit) {
        output.write(reinterpret_cast<const char*>(frame.data()),
                     static_cast<std::streamsize>(frame.size()));
    } else {
        std::array<char, 2> converted{};
        for (std::size_t offset = 0; offset < frame.size(); offset += 2) {
            const auto low = std::to_integer<std::uint8_t>(frame[offset]);
            const auto high = std::to_integer<std::uint8_t>(frame[offset + 1]);
            const auto unsignedValue = static_cast<std::uint16_t>(low | (high << 8U));
            const auto signedEncoding = static_cast<std::uint16_t>(unsignedValue ^ 0x8000U);
            converted[0] = static_cast<char>((signedEncoding >> 8U) & 0xFFU);
            converted[1] = static_cast<char>(signedEncoding & 0xFFU);
            output.write(converted.data(), 2);
        }
    }
    writePadding(output, frameBytes_, '\0');
    output.flush();
    if (!output) throw std::runtime_error("FITS frame write failed");
    ++frameCount_;
}

void FitsSequenceWriter::close() noexcept { open_ = false; }
bool FitsSequenceWriter::isOpen() const noexcept { return open_; }
std::uint32_t FitsSequenceWriter::frameCount() const noexcept { return frameCount_; }
std::uint64_t FitsSequenceWriter::expectedFrameBytes() const noexcept { return frameBytes_; }

std::filesystem::path FitsSequenceWriter::framePath(std::uint32_t oneBasedIndex) const
{
    std::ostringstream suffix;
    suffix << '_' << std::setfill('0') << std::setw(6) << oneBasedIndex << ".fits";
    return basePath_.parent_path() / (basePath_.stem().string() + suffix.str());
}

} // namespace planetcapture
