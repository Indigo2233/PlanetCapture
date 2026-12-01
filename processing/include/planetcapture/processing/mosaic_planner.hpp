#pragma once

#include <cstdint>
#include <vector>

namespace planetcapture {

struct MosaicTile {
    std::uint32_t row{};
    std::uint32_t column{};
    double centerX{};
    double centerY{};
};

[[nodiscard]] std::vector<MosaicTile> planMosaic(
    double targetWidth,
    double targetHeight,
    double fieldWidth,
    double fieldHeight,
    double overlapFraction = 0.2);

// Plans the same edge-first snake traversal while omitting only camera
// footprints that do not intersect an elliptical Sun/Moon disc.
[[nodiscard]] std::vector<MosaicTile> planEllipticalMosaic(
    double targetWidth,
    double targetHeight,
    double fieldWidth,
    double fieldHeight,
    double overlapFraction = 0.2);

} // namespace planetcapture
