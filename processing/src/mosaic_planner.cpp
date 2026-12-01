#include "planetcapture/processing/mosaic_planner.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace planetcapture {

std::vector<MosaicTile> planMosaic(
    double targetWidth,
    double targetHeight,
    double fieldWidth,
    double fieldHeight,
    double overlapFraction)
{
    if (!(targetWidth > 0.0 && targetHeight > 0.0 && fieldWidth > 0.0 && fieldHeight > 0.0) ||
        !std::isfinite(targetWidth) || !std::isfinite(targetHeight) ||
        !std::isfinite(fieldWidth) || !std::isfinite(fieldHeight) ||
        !std::isfinite(overlapFraction) || overlapFraction < 0.0 || overlapFraction >= 1.0) {
        throw std::invalid_argument("Invalid mosaic dimensions or overlap");
    }
    const double stepX = fieldWidth * (1.0 - overlapFraction);
    const double stepY = fieldHeight * (1.0 - overlapFraction);
    const auto columns = static_cast<std::uint32_t>(std::max(
        1.0, std::ceil(std::max(0.0, targetWidth - fieldWidth) / stepX) + 1.0));
    const auto rows = static_cast<std::uint32_t>(std::max(
        1.0, std::ceil(std::max(0.0, targetHeight - fieldHeight) / stepY) + 1.0));
    const double coveredWidth = fieldWidth + (columns - 1U) * stepX;
    const double coveredHeight = fieldHeight + (rows - 1U) * stepY;
    const double startX = (targetWidth - coveredWidth) / 2.0 + fieldWidth / 2.0;
    const double startY = (targetHeight - coveredHeight) / 2.0 + fieldHeight / 2.0;

    std::vector<MosaicTile> tiles;
    tiles.reserve(static_cast<std::size_t>(rows) * columns);
    for (std::uint32_t row = 0; row < rows; ++row) {
        for (std::uint32_t order = 0; order < columns; ++order) {
            const auto column = row % 2U == 0U ? order : columns - 1U - order;
            tiles.push_back({row, column, startX + column * stepX, startY + row * stepY});
        }
    }
    return tiles;
}

std::vector<MosaicTile> planEllipticalMosaic(
    double targetWidth,
    double targetHeight,
    double fieldWidth,
    double fieldHeight,
    double overlapFraction)
{
    auto tiles = planMosaic(targetWidth, targetHeight, fieldWidth, fieldHeight,
                            overlapFraction);
    const double radiusX = targetWidth * 0.5;
    const double radiusY = targetHeight * 0.5;
    const double centerX = radiusX;
    const double centerY = radiusY;
    // A centred rectangular grid can leave its outermost frame centres well
    // outside a round target.  That wastes most of the four corner frames and
    // makes the first mount move unnecessarily long.  Pull only the frontier
    // centres inward; this retains overlap while leaving at most a narrow
    // safety margin outside the limb.
    const double insetX = std::min(radiusX, fieldWidth * 0.42);
    const double insetY = std::min(radiusY, fieldHeight * 0.42);
    for (auto& tile : tiles) {
        tile.centerX = std::clamp(tile.centerX, insetX, targetWidth - insetX);
        tile.centerY = std::clamp(tile.centerY, insetY, targetHeight - insetY);
    }
    std::erase_if(tiles, [&](const MosaicTile& tile) {
        // Reject a footprint that only grazes the disc.  A sampled area test
        // is more representative than the former rectangle/ellipse tangent
        // test and avoids near-empty corner recordings.
        int inside = 0;
        constexpr int samples = 11;
        for (int y = 0; y < samples; ++y) {
            for (int x = 0; x < samples; ++x) {
                const double px = tile.centerX +
                    (static_cast<double>(x) / (samples - 1) - 0.5) * fieldWidth;
                const double py = tile.centerY +
                    (static_cast<double>(y) / (samples - 1) - 0.5) * fieldHeight;
                const double nx = (px - centerX) / radiusX;
                const double ny = (py - centerY) / radiusY;
                if (nx * nx + ny * ny <= 1.0) ++inside;
            }
        }
        return inside < 12; // less than roughly ten percent useful target
    });
    std::vector<MosaicTile> unique;
    unique.reserve(tiles.size());
    for (const auto& tile : tiles) {
        const bool duplicate = std::ranges::any_of(unique, [&](const MosaicTile& item) {
            return std::abs(item.centerX - tile.centerX) < 1.0e-9 &&
                   std::abs(item.centerY - tile.centerY) < 1.0e-9;
        });
        if (!duplicate) unique.push_back(tile);
    }
    tiles = std::move(unique);
    return tiles;
}

} // namespace planetcapture
