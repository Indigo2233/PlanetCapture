#include "planetcapture/core/disk_tuning.hpp"
#include "planetcapture/automation/tuning_threshold.hpp"

#include <iostream>
#include <limits>
#include <stdexcept>

using namespace planetcapture;
using namespace std::chrono_literals;

void require(bool result, const char* message)
{
    if (!result) throw std::runtime_error(message);
}

int main()
{
    try {
        Frame frame;
        frame.descriptor.width = 320;
        frame.descriptor.height = 320;
        frame.descriptor.strideBytes = 320;
        frame.descriptor.pixelFormat = PixelFormat::Mono8;
        frame.data = std::make_shared<std::vector<std::byte>>(320 * 320, std::byte{10});
        for (int y = 0; y < 320; ++y) for (int x = 0; x < 320; ++x) {
            if (std::hypot(x - 160.0, y - 160.0) <= 140.0)
                frame.data->at(static_cast<std::size_t>(y * 320 + x)) = std::byte{150};
        }
        const auto full = analyzeFrame(frame);
        const auto centreOnly = analyzeFrame(frame, {80, 80, 160, 160});
        require(hasCompleteTuningAperture(full), "complete solar disc must be measurable");
        require(!centreOnly.objectDetected || centreOnly.objectClipped,
            "centre-only analysis intentionally misses/cuts the full disc");
        const auto measurement = analyzeAnnularSymmetry(frame, full.centroidX,
            full.centroidY, full.equivalentDiameter * 0.5, 0.0, 0.92);
        require(measurement.valid && diskTuningScore(measurement) > 98.0, "complete-disc tuning score");
        auto prominence = full;
        prominence.objectClipped = true;
        prominence.outlineFitReliable = true;
        require(hasCompleteTuningAperture(prominence), "edge-touching segmentation must not reject an intact fitted aperture");
        prominence.centroidX = 40.0;
        require(!hasCompleteTuningAperture(prominence), "partial disc must not trigger tuning");
        prominence = full;
        prominence.equivalentDiameter = std::numeric_limits<double>::quiet_NaN();
        require(!hasCompleteTuningAperture(prominence), "invalid geometry");
        TuningThresholdMonitor monitor;
        const auto t = TuningThresholdMonitor::Clock::time_point{} + 1h;
        require(!monitor.observe(70, 85, true, t), "single low sample cannot trigger");
        require(!monitor.observe(70, 85, true, t + 1s), "transient low score cannot trigger");
        require(monitor.observe(70, 85, true, t + 3s), "persistent low score triggers");
        monitor.attemptFinished(t + 3s, 30s);
        require(!monitor.observe(70, 85, true, t + 10s), "cooldown prevents repeated moves");
        require(monitor.remainingSeconds(t + 10s) == 23, "retry countdown");
        require(!monitor.observe(70, 85, true, t + 33s), "restart stable observation after cooldown");
        require(!monitor.observe(70, 85, true, t + 34s), "two fresh samples");
        require(monitor.observe(70, 85, true, t + 36s), "retry after cooldown and stability");
        monitor.reset();
        monitor.observe(70, 85, true, t);
        monitor.observe(70, 85, true, t + 1s);
        require(!monitor.observe(90, 85, true, t + 3s), "recovery cancels low-score trigger");
        require(!monitor.observe(70, 85, true, t + 4s), "new low period starts afresh");
        require(!monitor.observe(70, 85, false, t + 5s), "recording or invalid measurement cannot trigger");
        require(!monitor.observe(70, 85, true, t + 7s), "unsafe interval resets stability");
        require(!monitor.observe(std::numeric_limits<double>::quiet_NaN(), 85, true, t + 10s), "invalid score cannot trigger");
        require(!monitor.observe(70, std::numeric_limits<double>::quiet_NaN(), true, t + 11s), "invalid threshold cannot trigger");
        monitor.reset();
        for (int i = 0; i < 36000; ++i)
            require(!monitor.observe(95, 85, true, t + std::chrono::milliseconds(i * 150)), "healthy long run cannot trigger");
        std::cout << "Tuning geometry, threshold stability, retry, recovery and long-run checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
