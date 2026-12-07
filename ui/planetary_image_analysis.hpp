#pragma once
#include "planetcapture/core/frame_analyzer.hpp"
#include <memory>

namespace planetcapture::ui {
// Calculated in the analysis worker, on a bounded set of native-resolution patches.
enum FocusDetail : unsigned { Brenner = 1, Fourier = 2 };
struct FocusDetailResult { double brenner{}, fourier{}; };
FocusDetailResult measureFocusDetail(const Frame& frame, AnalysisRegion region, unsigned requested);

struct SurfaceGuideReference {
    struct Template;
    std::shared_ptr<const Template> image;
    AnalysisRegion search;
    AnalysisRegion patch;
    double anchorX{}, anchorY{};
    std::uint32_t frameWidth{}, frameHeight{};
    PixelFormat format{};
    BayerPattern bayer{};
    std::uint64_t generation{};
};
struct SurfaceGuideMatch { double x{}, y{}, score{}; bool valid{}; };
std::shared_ptr<const SurfaceGuideReference> lockSurfaceGuide(
    const Frame& frame, AnalysisRegion search, double x, double y, std::uint64_t generation);
SurfaceGuideMatch matchSurfaceGuide(const Frame& frame, const SurfaceGuideReference& reference);
}
