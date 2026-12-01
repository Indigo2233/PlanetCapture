#include "planetcapture/core/multi_camera_sync.hpp"

#include <algorithm>
#include <limits>

namespace planetcapture {
namespace {

template <class Iterator, class Projection>
std::chrono::nanoseconds span(Iterator first, Iterator last, Projection projection)
{
    if (first == last) return {};
    auto minimum = projection(*first);
    auto maximum = minimum;
    for (++first; first != last; ++first) {
        const auto value = projection(*first);
        minimum = std::min(minimum, value);
        maximum = std::max(maximum, value);
    }
    return std::chrono::duration_cast<std::chrono::nanoseconds>(maximum - minimum);
}

} // namespace

MultiCameraSyncSummary analyzeMultiCameraTiming(
    const std::map<std::string, CameraTimingSeries>& cameras,
    std::chrono::nanoseconds tolerance)
{
    MultiCameraSyncSummary result;
    result.cameraCount = cameras.size();
    if (cameras.empty() || tolerance < std::chrono::nanoseconds::zero()) return result;
    result.maximumStartSkew = span(cameras.begin(), cameras.end(),
        [](const auto& item) { return item.second.startedUtc; });
    auto commonFrames = std::numeric_limits<std::size_t>::max();
    for (const auto& [id, series] : cameras) {
        static_cast<void>(id);
        commonFrames = std::min(commonFrames, series.frameTimes.size());
    }
    if (commonFrames == std::numeric_limits<std::size_t>::max()) commonFrames = 0;
    long double totalNanoseconds{};
    for (std::size_t index = 0; index < commonFrames; ++index) {
        const auto skew = span(cameras.begin(), cameras.end(),
            [index](const auto& item) { return item.second.frameTimes[index]; });
        result.maximumFrameSkew = std::max(result.maximumFrameSkew, skew);
        totalNanoseconds += skew.count();
    }
    result.comparedFrames = commonFrames;
    if (commonFrames > 0) {
        result.meanFrameSkew = std::chrono::nanoseconds(
            static_cast<std::chrono::nanoseconds::rep>(totalNanoseconds / commonFrames));
    }
    result.withinTolerance = cameras.size() >= 2 && commonFrames > 0 &&
                             result.maximumStartSkew <= tolerance &&
                             result.maximumFrameSkew <= tolerance;
    return result;
}

} // namespace planetcapture
