#include "planetcapture/automation/power_telemetry.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace planetcapture {

PowerTelemetryHistory::PowerTelemetryHistory(std::size_t capacity)
    : capacity_(capacity)
{
    if (capacity == 0) throw std::invalid_argument("Power history capacity is zero");
}

void PowerTelemetryHistory::append(PowerTelemetrySample sample)
{
    for (const auto& channel : sample.channels) {
        if (channel.name.empty() || !std::isfinite(channel.voltage) ||
            !std::isfinite(channel.current)) {
            throw std::invalid_argument("Power channel sample is invalid");
        }
    }
    samples_.push_back(std::move(sample));
    while (samples_.size() > capacity_) samples_.pop_front();
}

const std::deque<PowerTelemetrySample>& PowerTelemetryHistory::samples() const noexcept
{
    return samples_;
}

PowerTelemetrySummary PowerTelemetryHistory::latestSummary(double warningMargin) const
{
    PowerTelemetrySummary summary;
    if (samples_.empty()) return summary;
    const auto& sample = samples_.back();
    for (const auto& channel : sample.channels) {
        const double watts = channel.enabled ? channel.voltage * channel.current : 0.0;
        summary.channelWatts[channel.name] = watts;
        summary.totalWatts += watts;
    }
    summary.dewMargin = sample.ambientTemperature - sample.dewPoint;
    summary.dewRisk = std::isfinite(summary.dewMargin) &&
                      summary.dewMargin <= std::max(0.0, warningMargin);
    return summary;
}

} // namespace planetcapture
