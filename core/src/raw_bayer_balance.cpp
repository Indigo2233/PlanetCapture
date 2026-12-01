#include "planetcapture/core/raw_bayer_balance.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace planetcapture {
namespace {

int bayerChannel(BayerPattern pattern, std::uint32_t x, std::uint32_t y)
{
    const bool evenX = (x & 1U) == 0;
    const bool evenY = (y & 1U) == 0;
    switch (pattern) {
    case BayerPattern::Rggb: return evenY ? (evenX ? 0 : 1) : (evenX ? 1 : 2);
    case BayerPattern::Grbg: return evenY ? (evenX ? 1 : 0) : (evenX ? 2 : 1);
    case BayerPattern::Gbrg: return evenY ? (evenX ? 1 : 2) : (evenX ? 0 : 1);
    case BayerPattern::Bggr: return evenY ? (evenX ? 2 : 1) : (evenX ? 1 : 0);
    case BayerPattern::None: break;
    }
    return 1;
}

bool validRawFrame(const Frame& frame)
{
    if (!frame.data || frame.descriptor.bayerPattern == BayerPattern::None ||
        (frame.descriptor.pixelFormat != PixelFormat::Raw8 &&
         frame.descriptor.pixelFormat != PixelFormat::Raw16) ||
        frame.descriptor.width == 0 || frame.descriptor.height == 0)
        return false;
    const auto bytesPerSample = bytesPerPixel(frame.descriptor.pixelFormat);
    return frame.descriptor.strideBytes >= frame.descriptor.width * bytesPerSample &&
        frame.data->size() >= static_cast<std::size_t>(frame.descriptor.strideBytes) *
                                  frame.descriptor.height;
}

int readSample(const std::byte* bytes, std::size_t offset, bool sixteen)
{
    const int low = std::to_integer<unsigned char>(bytes[offset]);
    return sixteen ? low + (std::to_integer<unsigned char>(bytes[offset + 1]) << 8)
                   : low;
}

} // namespace

bool isNeutralRawBayerBalance(const RawBayerBalance& balance) noexcept
{
    return balance.whitePercent == std::array<int, 3>{100, 100, 100} &&
           balance.blackDigitalNumbers == std::array<int, 3>{0, 0, 0};
}

std::optional<RawBayerStatistics> measureRawBayerChannels(const Frame& frame)
{
    if (!validRawFrame(frame)) return std::nullopt;
    const bool sixteen = frame.descriptor.pixelFormat == PixelFormat::Raw16;
    const int maximum = sixteen ? 65'535 : 255;
    const auto* bytes = frame.data->data();
    std::vector<std::uint32_t> histogram(
        static_cast<std::size_t>(maximum + 1) * 3U);
    std::array<double, 3> sums{};
    std::array<int, 3> counts{};
    std::array<int, 3> allCounts{};
    // Every eighth Bayer cell retains the 2x2 R/G/G/B ratio while bounding
    // overhead on a full-resolution, high-frame-rate camera.
    for (std::uint32_t y = 0; y + 1 < frame.descriptor.height; y += 16) {
        for (std::uint32_t x = 0; x + 1 < frame.descriptor.width; x += 16) {
            for (std::uint32_t dy = 0; dy < 2; ++dy) {
                for (std::uint32_t dx = 0; dx < 2; ++dx) {
                    const auto offset = static_cast<std::size_t>(y + dy) *
                        frame.descriptor.strideBytes +
                        static_cast<std::size_t>(x + dx) * (sixteen ? 2U : 1U);
                    const int value = readSample(bytes, offset, sixteen);
                    const int channel = bayerChannel(
                        frame.descriptor.bayerPattern, x + dx, y + dy);
                    ++histogram[static_cast<std::size_t>(channel) *
                                (maximum + 1) + value];
                    ++allCounts[channel];
                    if (value >= maximum * 0.03 && value <= maximum * 0.90) {
                        sums[channel] += value;
                        ++counts[channel];
                    }
                }
            }
        }
    }
    if (*std::min_element(allCounts.begin(), allCounts.end()) < 32)
        return std::nullopt;
    RawBayerStatistics result;
    result.maximumValue = maximum;
    for (int channel = 0; channel < 3; ++channel) {
        result.midtoneCount[channel] = counts[channel];
        result.midtoneMean[channel] = counts[channel] > 0
            ? sums[channel] / counts[channel] : 0.0;
        int cumulative = 0;
        bool lowFound = false;
        for (int bin = 0; bin <= maximum; ++bin) {
            cumulative += static_cast<int>(histogram[
                static_cast<std::size_t>(channel) * (maximum + 1) + bin]);
            if (!lowFound && cumulative >= allCounts[channel] / 20) {
                result.lowPercentile[channel] = bin;
                lowFound = true;
            }
            if (cumulative >= allCounts[channel] * 9 / 10) {
                result.highPercentile[channel] = bin;
                break;
            }
        }
    }
    return result;
}

std::optional<RawBayerBalance> recommendRawWhiteBalance(
    const RawBayerStatistics& statistics, const RawBayerBalance& current)
{
    if (*std::min_element(statistics.midtoneCount.begin(),
                          statistics.midtoneCount.end()) < 32 ||
        *std::min_element(statistics.midtoneMean.begin(),
                          statistics.midtoneMean.end()) <= 0.0)
        return std::nullopt;
    auto result = current;
    const double blackScale = statistics.maximumValue == 255 ? 257.0 : 1.0;
    const double green = statistics.midtoneMean[1] -
                         current.blackDigitalNumbers[1] / blackScale;
    if (green <= 0.0) return std::nullopt;
    for (int channel = 0; channel < 3; ++channel) {
        const double value = statistics.midtoneMean[channel] -
                             current.blackDigitalNumbers[channel] / blackScale;
        if (value <= 0.0) return std::nullopt;
        result.whitePercent[channel] = std::clamp(
            static_cast<int>(std::lround(100.0 * green / value)), 25, 400);
    }
    result.whitePercent[1] = 100;
    return result;
}

std::optional<RawBayerBalance> recommendRawBlackBalance(
    const RawBayerStatistics& statistics, const RawBayerBalance& current)
{
    if (statistics.maximumValue <= 0 ||
        *std::max_element(statistics.highPercentile.begin(),
                          statistics.highPercentile.end()) >
            statistics.maximumValue * 0.12)
        return std::nullopt; // the sensor must be covered
    auto result = current;
    result.blackDigitalNumbers = statistics.lowPercentile;
    if (statistics.maximumValue == 255) {
        for (auto& value : result.blackDigitalNumbers) value *= 257;
    }
    return result;
}

void applyRawBayerBalance(Frame& frame, const RawBayerBalance& balance)
{
    if (isNeutralRawBayerBalance(balance)) return;
    if (!validRawFrame(frame))
        throw std::invalid_argument("RAW Bayer balance requires a valid Bayer frame");
    const bool sixteen = frame.descriptor.pixelFormat == PixelFormat::Raw16;
    const int maximum = sixteen ? 65'535 : 255;
    auto* bytes = frame.data->data();
    for (std::uint32_t y = 0; y < frame.descriptor.height; ++y) {
        const auto row = static_cast<std::size_t>(y) * frame.descriptor.strideBytes;
        for (std::uint32_t x = 0; x < frame.descriptor.width; ++x) {
            const int channel = bayerChannel(frame.descriptor.bayerPattern, x, y);
            const auto offset = row + static_cast<std::size_t>(x) *
                (sixteen ? 2U : 1U);
            const int original = readSample(bytes, offset, sixteen);
            const int black = sixteen
                ? balance.blackDigitalNumbers[channel]
                : (balance.blackDigitalNumbers[channel] + 128) / 257;
            const int corrected = std::clamp(
                (std::max(0, original - black) *
                    balance.whitePercent[channel] + 50) / 100,
                0, maximum);
            bytes[offset] = static_cast<std::byte>(corrected & 0xff);
            if (sixteen)
                bytes[offset + 1] = static_cast<std::byte>(corrected >> 8);
        }
    }
}

} // namespace planetcapture
