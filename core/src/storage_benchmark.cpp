#include "planetcapture/core/storage_benchmark.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <limits>
#include <thread>
#include <vector>

namespace planetcapture {
namespace {

class TemporaryBenchmarkFile final {
public:
    explicit TemporaryBenchmarkFile(std::filesystem::path path) : path_(std::move(path)) {}
    ~TemporaryBenchmarkFile()
    {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
private:
    std::filesystem::path path_;
};

} // namespace

StorageBenchmarkResult benchmarkCaptureStorage(
    const std::filesystem::path& directory, std::uint64_t testBytes,
    std::uint64_t bytesPerFrame, std::stop_token stopToken)
{
    StorageBenchmarkResult result;
    constexpr std::uint64_t maximumTestBytes = 1024ULL * 1024ULL * 1024ULL;
    if (testBytes == 0 || testBytes > maximumTestBytes) {
        result.message = "Storage benchmark size is outside (0, 1 GiB]";
        return result;
    }
    std::error_code error;
    if (!std::filesystem::is_directory(directory, error) || error) {
        result.message = "Storage benchmark directory is unavailable";
        return result;
    }
    const auto token = std::chrono::steady_clock::now().time_since_epoch().count();
    TemporaryBenchmarkFile temporary(
        directory / (".planetcapture-benchmark-" + std::to_string(token) + ".tmp"));
    std::ofstream output(temporary.path(), std::ios::binary | std::ios::trunc);
    if (!output) {
        result.message = "Unable to create storage benchmark file";
        return result;
    }
    constexpr std::size_t chunkBytes = 4U * 1024U * 1024U;
    std::vector<char> chunk(chunkBytes, '\0');
    const auto started = std::chrono::steady_clock::now();
    while (result.bytesWritten < testBytes && !stopToken.stop_requested()) {
        const auto remaining = testBytes - result.bytesWritten;
        const auto count = static_cast<std::streamsize>(
            std::min<std::uint64_t>(remaining, chunk.size()));
        output.write(chunk.data(), count);
        if (!output) {
            result.message = "Storage benchmark write failed";
            return result;
        }
        result.bytesWritten += static_cast<std::uint64_t>(count);
    }
    output.flush();
    if (!output) {
        result.message = "Storage benchmark flush failed";
        return result;
    }
    const auto elapsed = std::chrono::steady_clock::now() - started;
    result.seconds = std::chrono::duration<double>(elapsed).count();
    result.cancelled = stopToken.stop_requested();
    result.completed = !result.cancelled && result.bytesWritten == testBytes;
    if (result.seconds > 0.0) {
        result.megabytesPerSecond =
            static_cast<double>(result.bytesWritten) / (1024.0 * 1024.0) / result.seconds;
        result.safeMegabytesPerSecond = result.megabytesPerSecond * 0.8;
        if (bytesPerFrame > 0) {
            result.sustainableFramesPerSecond =
                result.safeMegabytesPerSecond * 1024.0 * 1024.0 /
                static_cast<double>(bytesPerFrame);
        }
    }
    result.message = result.cancelled ? "Storage benchmark cancelled"
                                      : "Storage benchmark completed";
    return result;
}

} // namespace planetcapture
