#include "planetcapture/core/auto_exposure.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace planetcapture {

AutoExposureResult calculateAutoExposure(
    const CameraSettings& current,
    const CameraCapabilities& capabilities,
    double measuredMeanLuma,
    double saturatedFraction,
    AutoExposureSettings settings)
{
    if (!std::isfinite(measuredMeanLuma) || !std::isfinite(saturatedFraction) ||
        !std::isfinite(settings.targetLuma) || !std::isfinite(settings.tolerance) ||
        !std::isfinite(settings.saturationLimit) ||
        !std::isfinite(settings.maximumScalePerStep) ||
        measuredMeanLuma < 0.0 || saturatedFraction < 0.0 ||
        settings.targetLuma <= 0.0 || settings.targetLuma > 255.0 ||
        settings.tolerance < 0.0 || settings.tolerance > 1.0 ||
        settings.saturationLimit < 0.0 || settings.saturationLimit > 1.0 ||
        settings.maximumScalePerStep <= 1.0) {
        throw std::invalid_argument("Invalid automatic exposure input");
    }

    AutoExposureResult result{current};
    const bool saturated = saturatedFraction > settings.saturationLimit;
    const double denominator = std::max(1.0, measuredMeanLuma);
    double scale = saturated ? 0.5 : settings.targetLuma / denominator;
    scale = std::clamp(
        scale, 1.0 / settings.maximumScalePerStep, settings.maximumScalePerStep);
    const double relativeError =
        std::abs(measuredMeanLuma - settings.targetLuma) / settings.targetLuma;
    if (!saturated && relativeError <= settings.tolerance) {
        return result;
    }

    const auto proposedExposure = static_cast<std::int64_t>(std::llround(
        static_cast<double>(current.exposureMicroseconds) * scale));
    result.requested.exposureMicroseconds = std::clamp(
        proposedExposure,
        capabilities.exposureMicroseconds.minimum,
        capabilities.exposureMicroseconds.maximum);
    result.changed =
        result.requested.exposureMicroseconds != current.exposureMicroseconds;
    result.saturationProtection = saturated;

    if (!result.changed && !saturated) {
        const double normalizedError =
            (settings.targetLuma - measuredMeanLuma) / settings.targetLuma;
        const auto gainDelta = static_cast<std::int64_t>(std::llround(
            normalizedError * static_cast<double>(
                capabilities.gain.maximum - capabilities.gain.minimum) * 0.2));
        result.requested.gain = std::clamp(
            current.gain + gainDelta,
            capabilities.gain.minimum, capabilities.gain.maximum);
        result.changed = result.requested.gain != current.gain;
    }
    return result;
}

} // namespace planetcapture
