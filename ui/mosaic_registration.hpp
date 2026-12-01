#pragma once

#include <QImage>
#include <QPointF>

#include <limits>
#include <optional>

namespace planetcapture::ui {

struct MosaicTranslationRegistration {
    // Displacement of the camera centre between the first and second frame.
    // A positive X value means the camera moved toward the sensor's +X axis,
    // so scene features appear shifted toward -X in the second frame.
    QPointF cameraCenterDisplacementPixels;
    double score{};
    double overlap{};
    bool valid{};
};

struct MosaicRegistrationHint {
    // Use a vector hint after axis calibration. During the two calibration
    // probes only the displacement magnitude is known.
    std::optional<QPointF> expectedDisplacementPixels;
    double expectedMagnitudePixels{-1.0};
    double tolerancePixels{std::numeric_limits<double>::infinity()};
};

[[nodiscard]] MosaicTranslationRegistration registerMosaicTranslation(
    const QImage& firstImage, const QImage& secondImage,
    const MosaicRegistrationHint& hint = {});

} // namespace planetcapture::ui
