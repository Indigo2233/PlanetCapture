#include "planetcapture/recording/avi_writer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace planetcapture {
namespace {

void fourcc(std::ostream& output, std::string_view value)
{
    if (value.size() != 4) throw std::logic_error("AVI FourCC must be four bytes");
    output.write(value.data(), 4);
}

template <typename T>
void little(std::ostream& output, T value)
{
    using U = std::make_unsigned_t<T>;
    const U bits = static_cast<U>(value);
    std::array<char, sizeof(T)> bytes{};
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        bytes[index] = static_cast<char>((bits >> (index * 8U)) & 0xFFU);
    }
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

void patch32(std::ofstream& stream, std::streampos offset, std::uint32_t value)
{
    const auto current = stream.tellp();
    stream.seekp(offset);
    little(stream, value);
    stream.seekp(current);
}

std::uint32_t checked32(std::streamoff value, std::string_view what)
{
    if (value < 0 || static_cast<std::uint64_t>(value) >
                         std::numeric_limits<std::uint32_t>::max()) {
        throw std::overflow_error("AVI exceeds 32-bit " + std::string(what));
    }
    return static_cast<std::uint32_t>(value);
}

} // namespace

AviWriter::~AviWriter()
{
    try { close(); } catch (...) {}
}

void AviWriter::open(
    const std::filesystem::path& path, std::uint32_t width, std::uint32_t height,
    PixelFormat pixelFormat, double framesPerSecond)
{
    if (isOpen()) throw std::logic_error("AVI writer is already open");
    if (width == 0 || height == 0 || width > 32767 || height > 32767 ||
        !std::isfinite(framesPerSecond) ||
        framesPerSecond <= 0.0) {
        throw std::invalid_argument("AVI format is invalid");
    }
    if (pixelFormat != PixelFormat::Mono8 && pixelFormat != PixelFormat::Raw8 &&
        pixelFormat != PixelFormat::Bgr24 && pixelFormat != PixelFormat::Rgb24) {
        throw std::invalid_argument("AVI supports Mono8/Raw8/RGB24/BGR24 frames");
    }
    if (std::filesystem::exists(path)) throw std::runtime_error("Refusing to overwrite AVI file");
    path_ = path;
    width_ = width;
    height_ = height;
    bytesPerPixel_ = pixelFormat == PixelFormat::Bgr24 ||
                             pixelFormat == PixelFormat::Rgb24 ? 3U : 1U;
    swapRgb_ = pixelFormat == PixelFormat::Rgb24;
    rowBytes_ = width_ * bytesPerPixel_;
    storedRowBytes_ = (rowBytes_ + 3U) & ~3U;
    imageBytes_ = storedRowBytes_ * height_;
    frameBytes_ = static_cast<std::uint64_t>(rowBytes_) * height_;
    frameCount_ = 0;
    index_.clear();
    finalized_ = false;
    stream_.open(path, std::ios::binary | std::ios::out | std::ios::trunc);
    if (!stream_) { finalized_ = true; throw std::runtime_error("Unable to create AVI file"); }

    fourcc(stream_, "RIFF");
    riffSizeOffset_ = stream_.tellp(); little<std::uint32_t>(stream_, 0);
    fourcc(stream_, "AVI ");
    const auto hdrlStart = stream_.tellp();
    fourcc(stream_, "LIST"); const auto hdrlSizeOffset = stream_.tellp();
    little<std::uint32_t>(stream_, 0); fourcc(stream_, "hdrl");
    fourcc(stream_, "avih"); little<std::uint32_t>(stream_, 56);
    little<std::uint32_t>(stream_, static_cast<std::uint32_t>(
        std::llround(1'000'000.0 / framesPerSecond)));
    little<std::uint32_t>(stream_, static_cast<std::uint32_t>(
        std::min<double>(std::numeric_limits<std::uint32_t>::max(),
                         imageBytes_ * framesPerSecond)));
    little<std::uint32_t>(stream_, 0); little<std::uint32_t>(stream_, 0x10);
    mainFrameCountOffset_ = stream_.tellp(); little<std::uint32_t>(stream_, 0);
    little<std::uint32_t>(stream_, 0); little<std::uint32_t>(stream_, 1);
    little<std::uint32_t>(stream_, imageBytes_);
    little<std::uint32_t>(stream_, width_); little<std::uint32_t>(stream_, height_);
    for (int index = 0; index < 4; ++index) little<std::uint32_t>(stream_, 0);

    const auto strlStart = stream_.tellp();
    fourcc(stream_, "LIST"); const auto strlSizeOffset = stream_.tellp();
    little<std::uint32_t>(stream_, 0); fourcc(stream_, "strl");
    fourcc(stream_, "strh"); little<std::uint32_t>(stream_, 56);
    fourcc(stream_, "vids"); fourcc(stream_, "DIB ");
    little<std::uint32_t>(stream_, 0); little<std::uint16_t>(stream_, 0);
    little<std::uint16_t>(stream_, 0); little<std::uint32_t>(stream_, 0);
    little<std::uint32_t>(stream_, 1000);
    little<std::uint32_t>(stream_, static_cast<std::uint32_t>(std::llround(framesPerSecond * 1000.0)));
    little<std::uint32_t>(stream_, 0);
    streamFrameCountOffset_ = stream_.tellp(); little<std::uint32_t>(stream_, 0);
    little<std::uint32_t>(stream_, imageBytes_); little<std::int32_t>(stream_, -1);
    little<std::uint32_t>(stream_, 0);
    little<std::int16_t>(stream_, 0); little<std::int16_t>(stream_, 0);
    little<std::int16_t>(stream_, static_cast<std::int16_t>(std::min<std::uint32_t>(width_, 32767)));
    little<std::int16_t>(stream_, static_cast<std::int16_t>(std::min<std::uint32_t>(height_, 32767)));

    const std::uint32_t paletteBytes = bytesPerPixel_ == 1 ? 1024U : 0U;
    fourcc(stream_, "strf"); little<std::uint32_t>(stream_, 40U + paletteBytes);
    little<std::uint32_t>(stream_, 40); little<std::int32_t>(stream_, width_);
    little<std::int32_t>(stream_, height_); little<std::uint16_t>(stream_, 1);
    little<std::uint16_t>(stream_, static_cast<std::uint16_t>(bytesPerPixel_ * 8U));
    little<std::uint32_t>(stream_, 0); little<std::uint32_t>(stream_, imageBytes_);
    little<std::int32_t>(stream_, 0); little<std::int32_t>(stream_, 0);
    little<std::uint32_t>(stream_, bytesPerPixel_ == 1 ? 256U : 0U);
    little<std::uint32_t>(stream_, bytesPerPixel_ == 1 ? 256U : 0U);
    if (bytesPerPixel_ == 1) {
        for (std::uint32_t value = 0; value < 256; ++value) {
            const char component = static_cast<char>(value);
            stream_.write(&component, 1); stream_.write(&component, 1);
            stream_.write(&component, 1); const char reserved = 0; stream_.write(&reserved, 1);
        }
    }
    const auto strlEnd = stream_.tellp();
    patch32(stream_, strlSizeOffset, checked32(strlEnd - strlStart - 8, "stream list size"));
    const auto hdrlEnd = stream_.tellp();
    patch32(stream_, hdrlSizeOffset, checked32(hdrlEnd - hdrlStart - 8, "header list size"));

    moviListStart_ = stream_.tellp();
    fourcc(stream_, "LIST"); moviSizeOffset_ = stream_.tellp();
    little<std::uint32_t>(stream_, 0); fourcc(stream_, "movi");
    if (!stream_) throw std::runtime_error("AVI header write failed");
}

void AviWriter::appendFrame(std::span<const std::byte> frame)
{
    if (!isOpen() || finalized_) throw std::logic_error("AVI writer is not open");
    if (frame.size() != frameBytes_) throw std::invalid_argument("AVI frame size mismatch");
    const auto chunkPosition = stream_.tellp();
    fourcc(stream_, "00db"); little<std::uint32_t>(stream_, imageBytes_);
    const std::array<char, 3> padding{};
    for (std::uint32_t row = 0; row < height_; ++row) {
        const auto sourceRow = height_ - 1U - row;
        const auto offset = static_cast<std::size_t>(sourceRow) * rowBytes_;
        if (!swapRgb_) {
            stream_.write(reinterpret_cast<const char*>(frame.data() + offset), rowBytes_);
        } else {
            for (std::uint32_t column = 0; column < width_; ++column) {
                const auto pixel = offset + static_cast<std::size_t>(column) * 3U;
                const std::array<char, 3> bgr{
                    std::to_integer<char>(frame[pixel + 2]),
                    std::to_integer<char>(frame[pixel + 1]),
                    std::to_integer<char>(frame[pixel])};
                stream_.write(bgr.data(), 3);
            }
        }
        stream_.write(padding.data(), storedRowBytes_ - rowBytes_);
    }
    if (imageBytes_ & 1U) stream_.put('\0');
    if (!stream_) throw std::runtime_error("AVI frame write failed");
    const auto relative = chunkPosition - (moviListStart_ + std::streamoff(8));
    index_.push_back({checked32(relative, "index offset"), imageBytes_});
    ++frameCount_;
}

void AviWriter::close()
{
    if (!stream_.is_open()) return;
    if (!finalized_) finalize();
    stream_.close();
    if (stream_.fail()) throw std::runtime_error("AVI close failed");
}

bool AviWriter::isOpen() const noexcept { return stream_.is_open(); }
std::uint32_t AviWriter::frameCount() const noexcept { return frameCount_; }
std::uint64_t AviWriter::expectedFrameBytes() const noexcept { return frameBytes_; }

void AviWriter::finalize()
{
    const auto moviEnd = stream_.tellp();
    patch32(stream_, moviSizeOffset_, checked32(moviEnd - moviListStart_ - 8, "movie list size"));
    fourcc(stream_, "idx1");
    little<std::uint32_t>(stream_, checked32(
        static_cast<std::streamoff>(index_.size() * 16U), "index size"));
    for (const auto& entry : index_) {
        fourcc(stream_, "00db"); little<std::uint32_t>(stream_, 0x10);
        little(stream_, entry.offset); little(stream_, entry.size);
    }
    const auto end = stream_.tellp();
    patch32(stream_, mainFrameCountOffset_, frameCount_);
    patch32(stream_, streamFrameCountOffset_, frameCount_);
    patch32(stream_, riffSizeOffset_, checked32(end - std::streamoff(8), "RIFF size"));
    stream_.flush();
    if (!stream_) throw std::runtime_error("AVI finalization failed");
    finalized_ = true;
}

} // namespace planetcapture
