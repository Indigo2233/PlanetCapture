#include "planetcapture/core/logging.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <format>
#include <iomanip>
#include <sstream>
#include <thread>

namespace planetcapture {
namespace {

const char* levelName(LogLevel level)
{
    switch (level) {
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Info: return "INFO";
    case LogLevel::Warning: return "WARN";
    case LogLevel::Error: return "ERROR";
    }
    return "UNKNOWN";
}

} // namespace

Logger& Logger::instance()
{
    static Logger logger;
    return logger;
}

Logger::~Logger()
{
    flush();
    {
        std::scoped_lock lock(mutex_);
        stopping_ = true;
    }
    workReady_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void Logger::setFile(
    std::filesystem::path path,
    std::uintmax_t maximumBytes,
    std::size_t retainedFiles)
{
    flush();
    std::scoped_lock lock(mutex_);
    path_ = std::move(path);
    maximumBytes_ = std::max<std::uintmax_t>(1, maximumBytes);
    retainedFiles_ = std::min<std::size_t>(retainedFiles, 20);
}

void Logger::write(LogLevel level, std::string_view component, std::string_view message) noexcept
{
    try {
        const auto now = std::chrono::system_clock::now();
        const auto seconds = std::chrono::floor<std::chrono::seconds>(now);
        std::ostringstream record;
        record << std::format("{:%FT%TZ}", seconds) << ' ' << levelName(level)
               << " [" << component << "] [tid=" << std::this_thread::get_id()
               << "] " << message << '\n';
        std::string text = std::move(record).str();
        std::unique_lock lock(mutex_);
        if (path_.empty()) {
            return;
        }
        // A broken or unavailable disk must never make capture threads grow an
        // unbounded diagnostics backlog. Prefer keeping capture responsive to
        // accepting more records after this generous safety ceiling is reached.
        constexpr std::size_t maximumPendingRecords = 8'192;
        if (pending_.size() >= maximumPendingRecords) {
            return;
        }
        ensureWorkerLocked();
        pending_.push_back(PendingRecord{
            path_, std::move(text), maximumBytes_, retainedFiles_,
            ++enqueuedSequence_});
        lock.unlock();
        workReady_.notify_one();
    } catch (...) {
    }
}

void Logger::flush() noexcept
{
    try {
        std::unique_lock lock(mutex_);
        const auto target = enqueuedSequence_;
        if (target == 0 || completedSequence_ >= target) return;
        queueDrained_.wait(lock, [this, target] {
            return completedSequence_ >= target ||
                   (!worker_.joinable() && pending_.empty());
        });
    } catch (...) {
    }
}

std::filesystem::path Logger::filePath() const
{
    std::scoped_lock lock(mutex_);
    return path_;
}

std::string Logger::snapshot(std::size_t maximumBytes) const
{
    try {
        const_cast<Logger*>(this)->flush();
        std::filesystem::path path;
        {
            std::scoped_lock lock(mutex_);
            path = path_;
        }
        if (path.empty() || maximumBytes == 0) {
            return {};
        }
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            return {};
        }
        input.seekg(0, std::ios::end);
        const std::streamoff size = input.tellg();
        if (size <= 0) {
            return {};
        }
        const auto count = std::min<std::uintmax_t>(
            static_cast<std::uintmax_t>(size), maximumBytes);
        input.seekg(size - static_cast<std::streamoff>(count), std::ios::beg);
        std::string result(static_cast<std::size_t>(count), '\0');
        input.read(result.data(), static_cast<std::streamsize>(result.size()));
        result.resize(static_cast<std::size_t>(input.gcount()));
        if (count < static_cast<std::uintmax_t>(size)) {
            const auto firstLine = result.find('\n');
            if (firstLine != std::string::npos) {
                result.erase(0, firstLine + 1);
            }
        }
        return result;
    } catch (...) {
        return {};
    }
}

void Logger::ensureWorkerLocked()
{
    if (!worker_.joinable() && !stopping_) {
        worker_ = std::thread([this] { workerLoop(); });
    }
}

void Logger::workerLoop() noexcept
{
    for (;;) {
        PendingRecord record;
        {
            std::unique_lock lock(mutex_);
            workReady_.wait(lock, [this] { return stopping_ || !pending_.empty(); });
            if (pending_.empty()) {
                if (stopping_) return;
                continue;
            }
            record = std::move(pending_.front());
            pending_.pop_front();
        }
        appendRecord(record);
        {
            std::scoped_lock lock(mutex_);
            completedSequence_ = std::max(completedSequence_, record.sequence);
        }
        queueDrained_.notify_all();
    }
}

void Logger::appendRecord(const PendingRecord& record) noexcept
{
    try {
        rotateIfNeeded(record.path, record.maximumBytes, record.retainedFiles);
        std::ofstream output(record.path, std::ios::app | std::ios::binary);
        if (!output) return;
        output.write(record.text.data(), static_cast<std::streamsize>(record.text.size()));
    } catch (...) {
    }
}

void Logger::rotateIfNeeded(const std::filesystem::path& path,
                            std::uintmax_t maximumBytes,
                            std::size_t retainedFiles) noexcept
{
    try {
        std::error_code error;
        if (!std::filesystem::exists(path, error) || error) {
            return;
        }
        const auto currentSize = std::filesystem::file_size(path, error);
        if (error || currentSize < maximumBytes) {
            return;
        }
        if (retainedFiles == 0) {
            std::filesystem::remove(path, error);
            return;
        }
        for (std::size_t index = retainedFiles; index > 1; --index) {
            auto older = path;
            older += "." + std::to_string(index - 1);
            auto newer = path;
            newer += "." + std::to_string(index);
            std::filesystem::remove(newer, error);
            error.clear();
            if (std::filesystem::exists(older, error) && !error) {
                std::filesystem::rename(older, newer, error);
            }
            error.clear();
        }
        auto first = path;
        first += ".1";
        std::filesystem::remove(first, error);
        error.clear();
        std::filesystem::rename(path, first, error);
    } catch (...) {
    }
}

} // namespace planetcapture
