#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <array>
#include <optional>

namespace planetcapture {

// Explicit software balance for Bayer RAW8/RAW16. Neutral defaults preserve
// the original sensor samples. Non-neutral settings also affect saved frames.
struct RawBayerBalance {
    std::array<int, 3> whitePercent{100, 100, 100};
    std::array<int, 3> blackDigitalNumbers{0, 0, 0};
};

struct RawBayerStatistics {
    std::array<double, 3> midtoneMean{};
    std::array<int, 3> lowPercentile{};
    std::array<int, 3> highPercentile{};
    std::array<int, 3> midtoneCount{};
    int maximumValue{};
};

[[nodiscard]] bool isNeutralRawBayerBalance(const RawBayerBalance& balance) noexcept;
[[nodiscard]] std::optional<RawBayerStatistics> measureRawBayerChannels(
    const Frame& frame);
[[nodiscard]] std::optional<RawBayerBalance> recommendRawWhiteBalance(
    const RawBayerStatistics& statistics, const RawBayerBalance& current);
[[nodiscard]] std::optional<RawBayerBalance> recommendRawBlackBalance(
    const RawBayerStatistics& statistics, const RawBayerBalance& current);
void applyRawBayerBalance(Frame& frame, const RawBayerBalance& balance);

} // namespace planetcapture
