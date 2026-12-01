#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace planetcapture {

struct StoragePreflightResult {
    bool ready{false};
    std::filesystem::path directory;
    std::uint64_t availableBytes{};
    std::uint64_t requiredBytes{};
    double estimatedSecondsAvailable{};
    std::string message;
};

[[nodiscard]] StoragePreflightResult inspectCaptureTarget(
    const std::filesystem::path& outputFile,
    std::uint64_t bytesPerSecond,
    std::uint64_t reserveBytes = 512U * 1024U * 1024U,
    double requestedSeconds = 60.0);

[[nodiscard]] double estimateBufferSeconds(
    std::size_t availableFrameSlots,
    std::size_t bytesPerFrame,
    double framesPerSecond) noexcept;

} // namespace planetcapture
