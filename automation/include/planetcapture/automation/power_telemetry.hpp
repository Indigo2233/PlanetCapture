#pragma once

#include <chrono>
#include <cstddef>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace planetcapture {

struct PowerChannelSample {
    std::string name;
    double voltage{};
    double current{};
    bool enabled{true};
};

struct PowerTelemetrySample {
    std::chrono::system_clock::time_point utc{std::chrono::system_clock::now()};
    std::vector<PowerChannelSample> channels;
    double ambientTemperature{};
    double dewPoint{};
};

struct PowerTelemetrySummary {
    double totalWatts{};
    double dewMargin{};
    bool dewRisk{false};
    std::map<std::string, double> channelWatts;
};

class PowerTelemetryHistory final {
public:
    explicit PowerTelemetryHistory(std::size_t capacity = 3600);
    void append(PowerTelemetrySample sample);
    [[nodiscard]] const std::deque<PowerTelemetrySample>& samples() const noexcept;
    [[nodiscard]] PowerTelemetrySummary latestSummary(double warningMargin = 3.0) const;

private:
    std::size_t capacity_;
    std::deque<PowerTelemetrySample> samples_;
};

} // namespace planetcapture
