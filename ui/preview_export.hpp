#pragma once

#include <QSize>
#include "display_tone.hpp"
#include <array>
#include <cstddef>

namespace planetcapture::ui {

enum class PreviewExportLayer : std::size_t {
    FrameInfo, Reticle, BodyOutline, CoordinateGrid, AxisCompass, ScaleBar,
    LunarFeatures, PlanetDetails, CatalogStars, DeepSky, Satellites,
    SolarActiveRegions, SolarFlares, SolarBrightRegion, SolarProminences,
    SolarEruptions, Guiding, Tuning, AnalysisAids, MeasurementTools,
    ReferenceImages, TargetNavigator, LinkedCameraFootprint, CalibrationMatches,
    Count
};

struct PreviewExportOptions {
    DisplayTone visitorTone;
    // Empty = native camera image dimensions. Smaller presets are bounds, not
    // a forced aspect ratio; never upscale a smaller camera image.
    QSize maximumSize{1920, 1080};
    double annotationTextScale{1.0};
    double annotationStrokeScale{1.0};
    bool followView{true};
    bool includeOverlays{true};
    std::array<bool, static_cast<std::size_t>(PreviewExportLayer::Count)> layers = [] {
        std::array<bool, static_cast<std::size_t>(PreviewExportLayer::Count)> values{};
        values.fill(true);
        return values;
    }();

    [[nodiscard]] bool includes(PreviewExportLayer layer) const noexcept {
        return includeOverlays && layers[static_cast<std::size_t>(layer)];
    }
};

} // namespace planetcapture::ui
