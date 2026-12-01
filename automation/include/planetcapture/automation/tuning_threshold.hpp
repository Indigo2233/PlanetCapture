#pragma once

#include <chrono>
#include <cmath>

namespace planetcapture {

class TuningThresholdMonitor {
public:
    using Clock = std::chrono::steady_clock;
    void reset() { belowSince_ = {}; belowSamples_ = 0; nextAttempt_ = {}; }
    // Only feed distinct, fresh measurements. Invalid/unsafe samples cannot
    // accumulate a trigger (clouds, recording, a moving motor, etc.).
    bool observe(double score, double threshold, bool allowed,
                 Clock::time_point now)
    {
        if (!allowed || !std::isfinite(score) || !std::isfinite(threshold) ||
            threshold <= 0.0 || threshold > 100.0 || score >= threshold) {
            belowSince_ = {}; belowSamples_ = 0; return false;
        }
        if (now < nextAttempt_) {
            belowSince_ = {}; belowSamples_ = 0; return false;
        }
        if (belowSamples_++ == 0) belowSince_ = now;
        return belowSamples_ >= 3 && now - belowSince_ >= std::chrono::seconds(3);
    }
    void attemptFinished(Clock::time_point now, std::chrono::seconds retryInterval)
    {
        belowSince_ = {}; belowSamples_ = 0;
        nextAttempt_ = now + retryInterval;
    }
    [[nodiscard]] int remainingSeconds(Clock::time_point now) const
    {
        if (now >= nextAttempt_) return 0;
        return static_cast<int>(std::chrono::ceil<std::chrono::seconds>(nextAttempt_ - now).count());
    }
private:
    Clock::time_point belowSince_{};
    Clock::time_point nextAttempt_{};
    int belowSamples_{};
};

} // namespace planetcapture
