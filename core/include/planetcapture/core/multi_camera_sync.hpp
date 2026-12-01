#pragma once

#include <chrono>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace planetcapture {

struct CameraTimingSeries {
    std::chrono::system_clock::time_point startedUtc;
    std::vector<std::chrono::system_clock::time_point> frameTimes;
};

struct MultiCameraSyncSummary {
    std::size_t cameraCount{};
    std::size_t comparedFrames{};
    std::chrono::nanoseconds maximumStartSkew{};
    std::chrono::nanoseconds maximumFrameSkew{};
    std::chrono::nanoseconds meanFrameSkew{};
    bool withinTolerance{false};
};

[[nodiscard]] MultiCameraSyncSummary analyzeMultiCameraTiming(
    const std::map<std::string, CameraTimingSeries>& cameras,
    std::chrono::nanoseconds tolerance);

} // namespace planetcapture
