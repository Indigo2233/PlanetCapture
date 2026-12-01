#pragma once

#include <QImage>
#include <QPointF>
#include <QByteArray>
#include <QString>
#include <QVector>

#include <optional>

namespace planetcapture::ui {

struct LunarReferenceRegistrationResult {
    bool valid{};
    bool mirrored{};
    double northClockwiseDegrees{};
    double rawReferenceRotationDegrees{};
    double score{-1.0};
    double runnerUpScore{-1.0};
    double ambiguityMargin{};
    double visibleFraction{};
    int comparedSamples{};
    int matchedFeaturePatches{};
    double meanFeaturePatchScore{};
    QPointF refinedLunarCenterPixels;
    double refinedLunarRadiusPixels{};
    QPointF centerCorrectionNormalized;
    double radiusCorrectionScale{1.0};
    bool surfaceFeatureMatch{};
    int sourceKeypoints{};
    int referenceKeypoints{};
    int candidateMatches{};
    double reprojectionRmsPixels{};
    double inlierCoverage{};
    QString diagnostic;
    QVector<QPointF> matchedSourcePoints;
    QVector<QPointF> matchedReferencePoints;
};

// Searches the entire phase-aware surface atlas using scale/rotation invariant
// descriptors. No limb, lunar centre, WCS position or previous fit is required.
// Mirror is a user-selected optical property, never an automatically searched
// alternative. A known optics radius constrains the result to +/-25 percent.
[[nodiscard]] LunarReferenceRegistrationResult registerLunarSurfaceFeatures(
    const QImage& sourceImage, const QImage& referenceImage,
    double referenceNorthClockwiseDegrees, bool mirrored,
    double expectedRadiusPixels = 0.0);

// Includes TIFF decoding for NASA's unlabelled high-resolution surface atlas.
[[nodiscard]] QImage decodeLunarReferenceImage(const QByteArray& bytes);

// Registers a partially visible lunar frame against a full-disc reference.
// The supplied centre is allowed to lie outside sourceImage; pixels outside the
// source remain invalid rather than becoming a false, rectangular feature.
[[nodiscard]] LunarReferenceRegistrationResult registerLunarReference(
    const QImage& sourceImage,
    const QPointF& lunarCenterPixels,
    double lunarRadiusPixels,
    const QImage& referenceImage,
    double referenceNorthClockwiseDegrees,
    bool mirrored,
    double expectedRadiusPixels = 0.0);

[[nodiscard]] std::optional<QPointF> projectSelenographicCoordinate(
    double longitudeDegrees,
    double latitudeDegrees,
    double subEarthLongitudeDegrees,
    double subEarthLatitudeDegrees,
    double diskRadiusPixels);

// A calibration explicitly accepted from the current lunar pixels outranks a
// sky-field solution.  A persisted calibration is only a fallback when no WCS
// is available, because it may belong to an earlier camera orientation.
[[nodiscard]] bool shouldUseLunarFeatureCalibration(
    bool moonTarget, bool featureCalibrationValid,
    bool explicitCurrentFrameOverride, bool hasSolvedField) noexcept;

} // namespace planetcapture::ui
