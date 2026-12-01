#pragma once

#include "planetcapture/core/frame_analyzer.hpp"
#include "planetcapture/core/scientific_tools.hpp"

#include <algorithm>
#include <cmath>

namespace planetcapture {

// Segmentation can touch an image edge because of a prominence or hot pixel.
// Judge the actual fitted measurement aperture, not that segmentation flag.
// Conversely a visible arc alone must not authorize a full-disc measurement.
inline bool hasCompleteTuningAperture(const FrameAnalysis& geometry)
{
    const double radius = geometry.equivalentDiameter * 0.5;
    if (!geometry.objectDetected || radius < 6.0 ||
        !std::isfinite(radius) || !std::isfinite(geometry.centroidX) ||
        !std::isfinite(geometry.centroidY) ||
        (geometry.objectClipped && !geometry.outlineFitReliable)) return false;
    const double aperture = radius * 0.92;
    return geometry.centroidX - aperture >= 0.0 &&
           geometry.centroidY - aperture >= 0.0 &&
           geometry.centroidX + aperture <= geometry.frameWidth - 1.0 &&
           geometry.centroidY + aperture <= geometry.frameHeight - 1.0;
}

inline double diskTuningScore(const AnnularSymmetryMeasurement& measurement)
{
    if (!measurement.valid) return 0.0;
    const double penalty = measurement.offsetPercentRadius * 0.12 +
                           measurement.annularNonUniformityPercent * 0.025;
    return std::clamp(100.0 * std::exp(-penalty), 0.0, 100.0);
}

} // namespace planetcapture
