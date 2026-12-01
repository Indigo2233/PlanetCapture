#pragma once

#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>

namespace planetcapture {

struct StorageBenchmarkResult {
    bool completed{false};
    bool cancelled{false};
    std::uint64_t bytesWritten{};
    double seconds{};
    double megabytesPerSecond{};
    double safeMegabytesPerSecond{};
    double sustainableFramesPerSecond{};
    std::string message;
};

[[nodiscard]] StorageBenchmarkResult benchmarkCaptureStorage(
    const std::filesystem::path& directory, std::uint64_t testBytes,
    std::uint64_t bytesPerFrame, std::stop_token stopToken = {});

} // namespace planetcapture
