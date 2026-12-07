#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <array>
#include <cstdint>

namespace planetcapture {

struct AnalysisRegion {
    std::uint32_t x{};
    std::uint32_t y{};
    std::uint32_t width{};
    std::uint32_t height{};
};

struct ChannelOffset {
    double x{};
    double y{};
    bool valid{false};
};

struct FrameAnalysis {
    std::uint64_t sequence{};
    std::uint32_t frameWidth{};
    std::uint32_t frameHeight{};
    std::uint64_t sampledPixels{};
    std::array<std::uint64_t, 256> histogram{};
    double minimumLuma{};
    double maximumLuma{};
    double meanLuma{};
    double percentile01{};
    double percentile50{};
    double percentile95{};
    double percentile99{};
    double contrast{};
    double saturatedFraction{};
    double sharpness{};
    double centroidX{};
    double centroidY{};
    double equivalentDiameter{};
    double objectDetectionThreshold{};
    bool objectDetected{false};
    bool objectClipped{false};
    bool outlineFitReliable{false};
    double outlineAngularCoverage{};
    double outlineFitRmsPixels{};
    double featureX{};
    double featureY{};
    double featureScore{};
    bool featureDetected{false};
    ChannelOffset redMinusGreen;
    ChannelOffset blueMinusGreen;
    double qualityScore{};
    double brennerFocus{}, fourierFocus{};
    std::uint64_t guidingReferenceGeneration{};
};

[[nodiscard]] FrameAnalysis analyzeFrame(
    const Frame& frame,
    AnalysisRegion region = {},
    double objectThresholdFraction = 0.20);

} // namespace planetcapture
