#pragma once

#include "planetcapture/core/camera_types.hpp"

namespace planetcapture {

struct AutoExposureSettings {
    double targetLuma{140.0};
    double tolerance{0.05};
    double saturationLimit{0.01};
    double maximumScalePerStep{2.0};
};

struct AutoExposureResult {
    CameraSettings requested;
    bool changed{false};
    bool saturationProtection{false};
};

[[nodiscard]] AutoExposureResult calculateAutoExposure(
    const CameraSettings& current,
    const CameraCapabilities& capabilities,
    double measuredMeanLuma,
    double saturatedFraction,
    AutoExposureSettings settings = {});

} // namespace planetcapture
