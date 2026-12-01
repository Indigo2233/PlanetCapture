#include "planetcapture/core/storage_preflight.hpp"

#include <cmath>
#include <limits>

namespace planetcapture {

StoragePreflightResult inspectCaptureTarget(
    const std::filesystem::path& outputFile,
    std::uint64_t bytesPerSecond,
    std::uint64_t reserveBytes,
    double requestedSeconds)
{
    StoragePreflightResult result;
    result.directory = outputFile.has_parent_path()
                           ? outputFile.parent_path()
                           : std::filesystem::current_path();

    std::error_code error;
    if (!std::filesystem::exists(result.directory, error) || error) {
        result.message = "Capture directory does not exist";
        return result;
    }
    if (!std::filesystem::is_directory(result.directory, error) || error) {
        result.message = "Capture target parent is not a directory";
        return result;
    }

    const auto space = std::filesystem::space(result.directory, error);
    if (error) {
        result.message = "Unable to query free disk space: " + error.message();
        return result;
    }
    result.availableBytes = space.available;

    const double safeSeconds =
        std::isfinite(requestedSeconds) && requestedSeconds > 0.0
            ? requestedSeconds
            : 0.0;
    const long double captureBytes =
        static_cast<long double>(bytesPerSecond) * safeSeconds;
    const long double required = captureBytes + static_cast<long double>(reserveBytes);
    result.requiredBytes = required >= std::numeric_limits<std::uint64_t>::max()
                               ? std::numeric_limits<std::uint64_t>::max()
                               : static_cast<std::uint64_t>(required);
    result.estimatedSecondsAvailable = bytesPerSecond == 0
                                           ? std::numeric_limits<double>::infinity()
                                           : static_cast<double>(result.availableBytes) /
                                                 static_cast<double>(bytesPerSecond);
    result.ready = result.availableBytes >= result.requiredBytes;
    result.message = result.ready
                         ? "Capture target has sufficient free space"
                         : "Insufficient free space for requested capture and reserve";
    return result;
}

double estimateBufferSeconds(
    std::size_t availableFrameSlots,
    std::size_t bytesPerFrame,
    double framesPerSecond) noexcept
{
    if (bytesPerFrame == 0 || !std::isfinite(framesPerSecond) || framesPerSecond <= 0.0) {
        return 0.0;
    }
    const long double bufferedBytes =
        static_cast<long double>(availableFrameSlots) * bytesPerFrame;
    const long double incomingBytesPerSecond =
        static_cast<long double>(bytesPerFrame) * framesPerSecond;
    return static_cast<double>(bufferedBytes / incomingBytesPerSecond);
}

} // namespace planetcapture
