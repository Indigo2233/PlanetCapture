#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <cstdint>
#include <vector>

namespace planetcapture {

enum class LiveStackMode {
    Mean,
    SigmaClipped,
};

struct LiveStackSettings {
    LiveStackMode mode{LiveStackMode::Mean};
    double rejectionSigma{4.0};
    std::uint32_t warmupFrames{5};
    double minimumNoiseAdu{1.0};
    bool normalizeFrameBrightness{false};
    double maximumNormalizationFactor{2.0};
};

struct LiveStackStatistics {
    std::uint64_t frames{};
    std::uint64_t acceptedSamples{};
    std::uint64_t rejectedSamples{};
    double rejectedPercent{};
    double latestNormalizationFactor{1.0};
};

class LiveStackAccumulator {
public:
    void setSettings(const LiveStackSettings& settings);
    [[nodiscard]] const LiveStackSettings& settings() const noexcept;
    void reset() noexcept;
    void add(const Frame& frame, int offsetX = 0, int offsetY = 0);
    [[nodiscard]] std::uint64_t frameCount() const noexcept;
    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] LiveStackStatistics statistics() const noexcept;
    [[nodiscard]] Frame averageFrame() const;

private:
    LiveStackSettings settings_;
    FrameDescriptor descriptor_;
    std::vector<double> sums_;
    std::vector<double> squaredSums_;
    std::vector<std::uint32_t> weights_;
    std::uint64_t frameCount_{};
    std::uint64_t acceptedSamples_{};
    std::uint64_t rejectedSamples_{};
    double referenceMean_{};
    double latestNormalizationFactor_{1.0};
};

} // namespace planetcapture
