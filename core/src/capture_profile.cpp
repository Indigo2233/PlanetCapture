#include "planetcapture/core/capture_profile.hpp"

#include <cmath>

namespace planetcapture {

CaptureProfileValidation validateCaptureProfile(const CaptureProfile& profile)
{
    if (profile.schemaVersion != 2 && profile.schemaVersion != 3) {
        return {false, "Unsupported capture profile schema"};
    }
    if (profile.name.empty()) return {false, "Capture profile name is empty"};
    if (profile.outputDirectory.empty()) return {false, "Capture output directory is empty"};
    if (profile.filenamePattern.empty()) return {false, "Capture filename pattern is empty"};
    if (profile.camera.exposureMicroseconds <= 0 ||
        !std::isfinite(profile.camera.requestedFramesPerSecond) ||
        profile.camera.requestedFramesPerSecond <= 0.0 ||
        profile.camera.binning == 0 || profile.camera.roi.width == 0 ||
        profile.camera.roi.height == 0) {
        return {false, "Capture camera settings are invalid"};
    }
    if (profile.limitKind != CaptureLimitKind::Manual && profile.limitValue == 0) {
        return {false, "Capture limit is zero"};
    }
    return {true, "Capture profile is valid"};
}

} // namespace planetcapture
