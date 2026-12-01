#pragma once

#include <filesystem>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>

namespace planetcapture {

enum class LogLevel { Debug, Info, Warning, Error };

class Logger {
public:
    static Logger& instance();
    ~Logger();

    void setFile(
        std::filesystem::path path,
        std::uintmax_t maximumBytes = 4U * 1024U * 1024U,
        std::size_t retainedFiles = 3);
    void write(LogLevel level, std::string_view component, std::string_view message) noexcept;
    void flush() noexcept;
    [[nodiscard]] std::filesystem::path filePath() const;
    [[nodiscard]] std::string snapshot(std::size_t maximumBytes = 2U * 1024U * 1024U) const;

private:
    struct PendingRecord {
        std::filesystem::path path;
        std::string text;
        std::uintmax_t maximumBytes{};
        std::size_t retainedFiles{};
        std::uint64_t sequence{};
    };

    Logger() = default;
    void ensureWorkerLocked();
    void workerLoop() noexcept;
    static void appendRecord(const PendingRecord& record) noexcept;
    static void rotateIfNeeded(const std::filesystem::path& path,
                               std::uintmax_t maximumBytes,
                               std::size_t retainedFiles) noexcept;

    mutable std::mutex mutex_;
    std::condition_variable workReady_;
    std::condition_variable queueDrained_;
    std::deque<PendingRecord> pending_;
    std::thread worker_;
    std::filesystem::path path_;
    std::uintmax_t maximumBytes_{4U * 1024U * 1024U};
    std::size_t retainedFiles_{3};
    std::uint64_t enqueuedSequence_{};
    std::uint64_t completedSequence_{};
    bool stopping_{};
};

} // namespace planetcapture
