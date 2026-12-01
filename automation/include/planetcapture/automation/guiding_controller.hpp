#pragma once

#include "planetcapture/automation/peripheral_devices.hpp"

#include <cstdint>

namespace planetcapture {

struct GuidingSettings {
    double rightAscensionAggressiveness{0.7};
    double declinationAggressiveness{0.7};
    double minimumMovePixels{0.5};
    double millisecondsPerPixel{60.0};
    std::uint32_t maximumPulseMilliseconds{1'000};
    double stopThresholdFactor{0.65};
    std::uint32_t activationSamples{2};
};

struct GuideMeasurement {
    double x{};
    double y{};
    double targetX{};
    double targetY{};
    bool valid{false};
};

struct GuideAxisCorrection {
    double errorPixels{};
    GuideDirection direction{GuideDirection::West};
    std::uint32_t pulseMilliseconds{};
    bool correcting{false};
    bool waitingForConfirmation{false};
};

struct GuideCorrection {
    GuideAxisCorrection rightAscension;
    GuideAxisCorrection declination;
    bool valid{false};
};

class GuidingController {
public:
    explicit GuidingController(GuidingSettings settings = {});
    void setSettings(GuidingSettings settings);
    [[nodiscard]] const GuidingSettings& settings() const noexcept;
    void reset() noexcept;
    [[nodiscard]] GuideCorrection compute(const GuideMeasurement& measurement);

private:
    struct AxisState {
        bool correcting{false};
        std::uint32_t outsideSamples{};
    };

    GuidingSettings settings_;
    AxisState rightAscensionState_;
    AxisState declinationState_;
};

} // namespace planetcapture
