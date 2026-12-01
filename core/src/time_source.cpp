#include "planetcapture/core/time_source.hpp"

#include <stdexcept>
#include <utility>

namespace planetcapture {

DisciplinedTimeSource::DisciplinedTimeSource(std::chrono::seconds staleAfter)
    : staleAfter_(staleAfter)
{
    if (staleAfter <= std::chrono::seconds::zero()) {
        throw std::invalid_argument("Time synchronization stale interval must be positive");
    }
}

void DisciplinedTimeSource::synchronize(
    std::chrono::system_clock::time_point referenceUtc,
    std::chrono::steady_clock::time_point referenceMonotonic,
    std::chrono::nanoseconds uncertainty, std::string source)
{
    if (uncertainty < std::chrono::nanoseconds::zero() || source.empty()) {
        throw std::invalid_argument("External time synchronization sample is invalid");
    }
    std::scoped_lock lock(mutex_);
    synchronized_ = true;
    referenceUtc_ = referenceUtc;
    referenceMonotonic_ = referenceMonotonic;
    uncertainty_ = uncertainty;
    source_ = std::move(source);
}

void DisciplinedTimeSource::clearSynchronization()
{
    std::scoped_lock lock(mutex_);
    synchronized_ = false;
    source_.clear();
}

PrecisionTimestamp DisciplinedTimeSource::now() const
{
    const auto monotonic = std::chrono::steady_clock::now();
    std::scoped_lock lock(mutex_);
    if (!synchronized_ || monotonic < referenceMonotonic_ ||
        monotonic - referenceMonotonic_ > staleAfter_) {
        return {std::chrono::system_clock::now(), monotonic,
                std::chrono::milliseconds(5), "System clock", false};
    }
    return {
        referenceUtc_ + std::chrono::duration_cast<std::chrono::system_clock::duration>(
                            monotonic - referenceMonotonic_),
        monotonic, uncertainty_, source_, true};
}

} // namespace planetcapture
