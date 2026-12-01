#include "lunar_reference_registration.hpp"

#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>

namespace planetcapture::ui {
namespace {

constexpr int kGeometryMapSize = 184;
// Local lunar work is commonly done with only 10-15% of the full disc in the
// frame.  The geometry pass stays compact, while the final angle pass retains
// enough spatial detail for sub-degree refinement without multiplying every
// centre/radius search by the high-resolution cost.
constexpr int kAngleMapSize = 368;
constexpr double kUsableDiskRadius = 0.91;

double signedDegrees(double value)
{
    return std::remainder(value, 360.0);
}

QImage normalizedLocalImage(const QImage& source, const QPointF& center,
                            double radius, int mapSize)
{
    if (source.isNull() || radius < 16.0) return {};
    QImage normalized(mapSize, mapSize, QImage::Format_ARGB32);
    normalized.fill(Qt::transparent);
    QPainter painter(&normalized);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(QRectF(0.0, 0.0, mapSize, mapSize),
                      source.convertToFormat(QImage::Format_ARGB32),
                      QRectF(center.x() - radius, center.y() - radius,
                             radius * 2.0, radius * 2.0));
    return normalized;
}

struct FeatureMap {
    int size{};
    std::vector<float> values;
    std::vector<std::uint8_t> valid;
    double validFraction{};
};

FeatureMap featureMap(const QImage& source, bool useAlphaMask, int mapSize)
{
    const auto image = source.convertToFormat(QImage::Format_ARGB32).scaled(
        mapSize, mapSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    FeatureMap result;
    result.size = mapSize;
    const auto pixelCount = static_cast<std::size_t>(mapSize * mapSize);
    result.values.assign(pixelCount, 0.0F);
    result.valid.assign(pixelCount, 0U);
    if (image.isNull()) return result;

    std::vector<float> gray(pixelCount, 0.0F);
    std::vector<double> integral(
        static_cast<std::size_t>((mapSize + 1) * (mapSize + 1)), 0.0);
    std::vector<int> countIntegral(
        static_cast<std::size_t>((mapSize + 1) * (mapSize + 1)), 0);
    int validCount = 0;
    const double diskRadius = mapSize * 0.5;
    for (int y = 0; y < mapSize; ++y) {
        double rowSum = 0.0;
        int rowCount = 0;
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < mapSize; ++x) {
            const auto index = static_cast<std::size_t>(y * mapSize + x);
            const double nx = (x + 0.5 - mapSize * 0.5) / diskRadius;
            const double ny = (y + 0.5 - mapSize * 0.5) / diskRadius;
            const bool inside = nx * nx + ny * ny <=
                                kUsableDiskRadius * kUsableDiskRadius;
            const bool alphaValid = !useAlphaMask || qAlpha(row[x]) >= 96;
            const bool valid = inside && alphaValid;
            const double value = valid ? qGray(row[x]) / 255.0 : 0.0;
            gray[index] = static_cast<float>(value);
            result.valid[index] = valid ? 1U : 0U;
            if (valid) {
                rowSum += value;
                ++rowCount;
                ++validCount;
            }
            const int stride = mapSize + 1;
            integral[static_cast<std::size_t>((y + 1) * stride + x + 1)] =
                integral[static_cast<std::size_t>(y * stride + x + 1)] + rowSum;
            countIntegral[static_cast<std::size_t>((y + 1) * stride + x + 1)] =
                countIntegral[static_cast<std::size_t>(y * stride + x + 1)] +
                rowCount;
        }
    }
    result.validFraction = validCount /
        (std::numbers::pi * std::pow(kUsableDiskRadius * diskRadius, 2.0));

    const auto localMean = [&](int x, int y) -> std::optional<double> {
        const int radius = std::max(6, mapSize * 6 / kGeometryMapSize);
        const int left = std::max(0, x - radius);
        const int right = std::min(mapSize - 1, x + radius);
        const int top = std::max(0, y - radius);
        const int bottom = std::min(mapSize - 1, y + radius);
        const int stride = mapSize + 1;
        const double sum =
            integral[static_cast<std::size_t>((bottom + 1) * stride + right + 1)] -
            integral[static_cast<std::size_t>(top * stride + right + 1)] -
            integral[static_cast<std::size_t>((bottom + 1) * stride + left)] +
            integral[static_cast<std::size_t>(top * stride + left)];
        const int count =
            countIntegral[static_cast<std::size_t>((bottom + 1) * stride + right + 1)] -
            countIntegral[static_cast<std::size_t>(top * stride + right + 1)] -
            countIntegral[static_cast<std::size_t>((bottom + 1) * stride + left)] +
            countIntegral[static_cast<std::size_t>(top * stride + left)];
        const int area = (right - left + 1) * (bottom - top + 1);
        if (count < area * 0.58) return std::nullopt;
        return sum / count;
    };

    for (int y = 1; y + 1 < mapSize; ++y) {
        for (int x = 1; x + 1 < mapSize; ++x) {
            const auto index = static_cast<std::size_t>(y * mapSize + x);
            const auto left = static_cast<std::size_t>(y * mapSize + x - 1);
            const auto right = static_cast<std::size_t>(y * mapSize + x + 1);
            const auto up = static_cast<std::size_t>((y - 1) * mapSize + x);
            const auto down = static_cast<std::size_t>((y + 1) * mapSize + x);
            if (!result.valid[index] || !result.valid[left] ||
                !result.valid[right] || !result.valid[up] ||
                !result.valid[down]) continue;
            const auto mean = localMean(x, y);
            if (!mean) continue;
            const double center = gray[index];
            const double laplacian = 4.0 * center - gray[left] - gray[right] -
                                     gray[up] - gray[down];
            const double highPass = center - *mean;
            // Preserve contrast polarity. Absolute edge magnitude made many
            // unrelated crater rims look interchangeable and could prefer a
            // geometrically wrong scale. Local signed contrast is insensitive
            // to the overall gamma/brightness difference but still identifies
            // dark maria, bright ejecta and paired crater edges uniquely.
            result.values[index] = static_cast<float>(
                std::asinh(12.0 * highPass + 2.0 * laplacian));
        }
    }
    return result;
}

struct Correlation {
    double score{-1.0};
    int samples{};
};

struct SimilarityTransform {
    double angleDegrees{};
    double scale{1.0};
    double shiftX{};
    double shiftY{};
    int matches{};
    double meanPatchScore{};
    bool valid{};
};

Correlation correlation(const FeatureMap& local, const FeatureMap& reference,
                        double degreesValue, bool mirrored,
                        double geometryScale = 1.0,
                        double geometryShiftX = 0.0,
                        double geometryShiftY = 0.0)
{
    if (local.size <= 0 || local.size != reference.size) return {};
    const int mapSize = local.size;
    const double angle = degreesValue * std::numbers::pi / 180.0;
    const double cosine = std::cos(angle);
    const double sine = std::sin(angle);
    const double diskRadius = mapSize * 0.5;
    double sumLocal = 0.0;
    double sumReference = 0.0;
    double sumLocalSquared = 0.0;
    double sumReferenceSquared = 0.0;
    double sumProduct = 0.0;
    int count = 0;

    const auto sampleReference = [&](double x, double y) -> std::optional<double> {
        if (x < 1.0 || y < 1.0 || x >= mapSize - 2.0 ||
            y >= mapSize - 2.0) return std::nullopt;
        const int x0 = static_cast<int>(std::floor(x));
        const int y0 = static_cast<int>(std::floor(y));
        const double fx = x - x0;
        const double fy = y - y0;
        const auto index = [mapSize](int px, int py) {
            return static_cast<std::size_t>(py * mapSize + px);
        };
        for (const auto [px, py] : {std::pair{x0, y0}, std::pair{x0 + 1, y0},
                                    std::pair{x0, y0 + 1},
                                    std::pair{x0 + 1, y0 + 1}}) {
            if (!reference.valid[index(px, py)]) return std::nullopt;
        }
        const auto at = [&](int px, int py) {
            return static_cast<double>(reference.values[index(px, py)]);
        };
        return (1.0 - fy) * ((1.0 - fx) * at(x0, y0) + fx * at(x0 + 1, y0)) +
               fy * ((1.0 - fx) * at(x0, y0 + 1) + fx * at(x0 + 1, y0 + 1));
    };

    for (int y = 3; y + 3 < mapSize; ++y) {
        for (int x = 3; x + 3 < mapSize; ++x) {
            const auto localIndex = static_cast<std::size_t>(y * mapSize + x);
            if (!local.valid[localIndex]) continue;
            const double nx = geometryScale *
                ((x + 0.5 - mapSize * 0.5) / diskRadius) + geometryShiftX;
            const double ny = geometryScale *
                ((y + 0.5 - mapSize * 0.5) / diskRadius) + geometryShiftY;
            double rx = cosine * nx + sine * ny;
            const double ry = -sine * nx + cosine * ny;
            if (mirrored) rx = -rx;
            const auto referenceValue = sampleReference(
                rx * diskRadius + mapSize * 0.5 - 0.5,
                ry * diskRadius + mapSize * 0.5 - 0.5);
            if (!referenceValue) continue;
            const double localValue = local.values[localIndex];
            sumLocal += localValue;
            sumReference += *referenceValue;
            sumLocalSquared += localValue * localValue;
            sumReferenceSquared += *referenceValue * *referenceValue;
            sumProduct += localValue * *referenceValue;
            ++count;
        }
    }
    if (count < 180) return {-1.0, count};
    const double covariance = sumProduct - sumLocal * sumReference / count;
    const double localVariance = sumLocalSquared - sumLocal * sumLocal / count;
    const double referenceVariance = sumReferenceSquared -
                                     sumReference * sumReference / count;
    const double denominator = std::sqrt(std::max(
        0.0, localVariance * referenceVariance));
    return {denominator > 1.0e-12 ? covariance / denominator : -1.0, count};
}

SimilarityTransform refineSimilarityFromFeaturePatches(
    const FeatureMap& local, const FeatureMap& reference,
    double initialAngleDegrees, bool mirrored, double initialScale,
    double initialShiftX, double initialShiftY)
{
    SimilarityTransform result;
    if (local.size < 64 || local.size != reference.size) return result;
    const int size = local.size;
    const double diskRadius = size * 0.5;
    struct KeyPoint { int x{}; int y{}; double strength{}; };
    std::vector<KeyPoint> candidates;
    for (int y = 8; y + 8 < size; y += 2) {
        for (int x = 8; x + 8 < size; x += 2) {
            const auto index = static_cast<std::size_t>(y * size + x);
            if (!local.valid[index]) continue;
            const double strength = std::abs(local.values[index]);
            if (strength >= 0.08) candidates.push_back({x, y, strength});
        }
    }
    std::ranges::sort(candidates, [](const KeyPoint& left,
                                     const KeyPoint& right) {
        return left.strength > right.strength;
    });
    std::vector<KeyPoint> keyPoints;
    for (const auto& candidate : candidates) {
        const bool tooClose = std::ranges::any_of(
            keyPoints, [&candidate](const KeyPoint& existing) {
                return std::hypot(candidate.x - existing.x,
                                  candidate.y - existing.y) < 13.0;
            });
        if (!tooClose) keyPoints.push_back(candidate);
        if (keyPoints.size() >= 72) break;
    }

    struct Match {
        double localX{};
        double localY{};
        double referenceX{};
        double referenceY{};
        double score{};
    };
    std::vector<Match> matches;
    const auto index = [size](int x, int y) {
        return static_cast<std::size_t>(y * size + x);
    };
    const auto patchScore = [&](int localX, int localY,
                                int referenceX, int referenceY) {
        double sumLocal = 0.0;
        double sumReference = 0.0;
        double sumLocalSquared = 0.0;
        double sumReferenceSquared = 0.0;
        double sumProduct = 0.0;
        int count = 0;
        constexpr int patchRadius = 5;
        for (int oy = -patchRadius; oy <= patchRadius; ++oy) {
            for (int ox = -patchRadius; ox <= patchRadius; ++ox) {
                const int lx = localX + ox;
                const int ly = localY + oy;
                const int rx = referenceX + ox;
                const int ry = referenceY + oy;
                if (lx < 0 || ly < 0 || lx >= size || ly >= size ||
                    rx < 0 || ry < 0 || rx >= size || ry >= size ||
                    !local.valid[index(lx, ly)] ||
                    !reference.valid[index(rx, ry)]) continue;
                const double localValue = local.values[index(lx, ly)];
                const double referenceValue = reference.values[index(rx, ry)];
                sumLocal += localValue;
                sumReference += referenceValue;
                sumLocalSquared += localValue * localValue;
                sumReferenceSquared += referenceValue * referenceValue;
                sumProduct += localValue * referenceValue;
                ++count;
            }
        }
        if (count < 68) return -1.0;
        const double covariance = sumProduct -
            sumLocal * sumReference / count;
        const double localVariance = sumLocalSquared -
            sumLocal * sumLocal / count;
        const double referenceVariance = sumReferenceSquared -
            sumReference * sumReference / count;
        const double denominator = std::sqrt(std::max(
            0.0, localVariance * referenceVariance));
        return denominator > 1.0e-12 ? covariance / denominator : -1.0;
    };

    const double initialAngle = initialAngleDegrees *
        std::numbers::pi / 180.0;
    const double initialCosine = std::cos(initialAngle);
    const double initialSine = std::sin(initialAngle);
    for (const auto& keyPoint : keyPoints) {
        const double localX = (keyPoint.x + 0.5 - size * 0.5) / diskRadius;
        const double localY = (keyPoint.y + 0.5 - size * 0.5) / diskRadius;
        const double shiftedX = initialScale * localX + initialShiftX;
        const double shiftedY = initialScale * localY + initialShiftY;
        double referenceX = initialCosine * shiftedX +
            initialSine * shiftedY;
        const double referenceY = -initialSine * shiftedX +
            initialCosine * shiftedY;
        if (mirrored) referenceX = -referenceX;
        const int predictedX = static_cast<int>(std::lround(
            referenceX * diskRadius + size * 0.5 - 0.5));
        const int predictedY = static_cast<int>(std::lround(
            referenceY * diskRadius + size * 0.5 - 0.5));
        double bestScore = -1.0;
        double runnerUp = -1.0;
        int bestX = predictedX;
        int bestY = predictedY;
        constexpr int searchRadius = 9;
        for (int dy = -searchRadius; dy <= searchRadius; ++dy) {
            for (int dx = -searchRadius; dx <= searchRadius; ++dx) {
                const double score = patchScore(
                    keyPoint.x, keyPoint.y, predictedX + dx, predictedY + dy);
                if (score > bestScore) {
                    if (std::hypot(bestX - (predictedX + dx),
                                   bestY - (predictedY + dy)) >= 3.0) {
                        runnerUp = std::max(runnerUp, bestScore);
                    }
                    bestScore = score;
                    bestX = predictedX + dx;
                    bestY = predictedY + dy;
                } else if (std::hypot(bestX - (predictedX + dx),
                                      bestY - (predictedY + dy)) >= 3.0) {
                    runnerUp = std::max(runnerUp, score);
                }
            }
        }
        if (bestScore < 0.32 || bestScore - runnerUp < 0.015) continue;
        double matchedX = (bestX + 0.5 - size * 0.5) / diskRadius;
        const double matchedY = (bestY + 0.5 - size * 0.5) / diskRadius;
        if (mirrored) matchedX = -matchedX;
        matches.push_back({localX, localY, matchedX, matchedY, bestScore});
    }
    if (matches.size() < 6) return result;

    const auto solve = [](const std::vector<Match>& points,
                          const std::vector<std::uint8_t>& included)
        -> std::optional<std::array<double, 4>> {
        double localCenterX = 0.0;
        double localCenterY = 0.0;
        double referenceCenterX = 0.0;
        double referenceCenterY = 0.0;
        int count = 0;
        for (std::size_t i = 0; i < points.size(); ++i) {
            if (!included[i]) continue;
            localCenterX += points[i].localX;
            localCenterY += points[i].localY;
            referenceCenterX += points[i].referenceX;
            referenceCenterY += points[i].referenceY;
            ++count;
        }
        if (count < 4) return std::nullopt;
        localCenterX /= count;
        localCenterY /= count;
        referenceCenterX /= count;
        referenceCenterY /= count;
        double denominator = 0.0;
        double aNumerator = 0.0;
        double bNumerator = 0.0;
        for (std::size_t i = 0; i < points.size(); ++i) {
            if (!included[i]) continue;
            const double x = points[i].localX - localCenterX;
            const double y = points[i].localY - localCenterY;
            const double u = points[i].referenceX - referenceCenterX;
            const double v = points[i].referenceY - referenceCenterY;
            denominator += x * x + y * y;
            aNumerator += x * u + y * v;
            bNumerator += y * u - x * v;
        }
        if (denominator < 1.0e-8) return std::nullopt;
        const double a = aNumerator / denominator;
        const double b = bNumerator / denominator;
        const double translationX = referenceCenterX -
            a * localCenterX - b * localCenterY;
        const double translationY = referenceCenterY +
            b * localCenterX - a * localCenterY;
        return std::array{a, b, translationX, translationY};
    };
    std::vector<std::uint8_t> included(matches.size(), 1U);
    auto fitted = solve(matches, included);
    if (!fitted) return result;
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<double> residuals;
        residuals.reserve(matches.size());
        for (std::size_t i = 0; i < matches.size(); ++i) {
            if (!included[i]) continue;
            const auto& match = matches[i];
            const double predictedX = (*fitted)[0] * match.localX +
                (*fitted)[1] * match.localY + (*fitted)[2];
            const double predictedY = -(*fitted)[1] * match.localX +
                (*fitted)[0] * match.localY + (*fitted)[3];
            residuals.push_back(std::hypot(
                predictedX - match.referenceX,
                predictedY - match.referenceY));
        }
        if (residuals.size() < 5) break;
        auto ordered = residuals;
        std::ranges::sort(ordered);
        const double median = ordered[ordered.size() / 2];
        const double limit = std::max(2.2 / diskRadius, median * 2.5);
        for (std::size_t i = 0; i < matches.size(); ++i) {
            const auto& match = matches[i];
            const double predictedX = (*fitted)[0] * match.localX +
                (*fitted)[1] * match.localY + (*fitted)[2];
            const double predictedY = -(*fitted)[1] * match.localX +
                (*fitted)[0] * match.localY + (*fitted)[3];
            included[i] = std::hypot(predictedX - match.referenceX,
                                     predictedY - match.referenceY) <= limit;
        }
        fitted = solve(matches, included);
        if (!fitted) return result;
    }
    const double a = (*fitted)[0];
    const double b = (*fitted)[1];
    const double scale = std::hypot(a, b);
    const double angle = std::atan2(b, a);
    const double cosine = std::cos(angle);
    const double sine = std::sin(angle);
    const double shiftX = cosine * (*fitted)[2] - sine * (*fitted)[3];
    const double shiftY = sine * (*fitted)[2] + cosine * (*fitted)[3];
    const int accepted = static_cast<int>(std::ranges::count(included, 1U));
    double scoreSum = 0.0;
    for (std::size_t i = 0; i < matches.size(); ++i) {
        if (included[i]) scoreSum += matches[i].score;
    }
    const double angleDegrees = angle * 180.0 / std::numbers::pi;
    if (accepted < 5 || scale < 0.72 || scale > 1.35 ||
        std::hypot(shiftX, shiftY) > 0.30 ||
        std::abs(signedDegrees(angleDegrees - initialAngleDegrees)) > 4.0 ||
        std::abs(scale - initialScale) > 0.06) return result;
    result.angleDegrees = angleDegrees;
    result.scale = scale;
    result.shiftX = shiftX;
    result.shiftY = shiftY;
    result.matches = accepted;
    result.meanPatchScore = scoreSum / accepted;
    result.valid = true;
    return result;
}

} // namespace

std::optional<QPointF> projectSelenographicCoordinate(
    double longitudeDegrees, double latitudeDegrees,
    double subEarthLongitudeDegrees, double subEarthLatitudeDegrees,
    double diskRadiusPixels)
{
    if (!std::isfinite(longitudeDegrees) || !std::isfinite(latitudeDegrees) ||
        !std::isfinite(subEarthLongitudeDegrees) ||
        !std::isfinite(subEarthLatitudeDegrees) ||
        !std::isfinite(diskRadiusPixels) || diskRadiusPixels <= 0.0) {
        return std::nullopt;
    }
    const double toRadians = std::numbers::pi / 180.0;
    const double longitude = longitudeDegrees * toRadians;
    const double latitude = latitudeDegrees * toRadians;
    const double viewLongitude = subEarthLongitudeDegrees * toRadians;
    const double viewLatitude = subEarthLatitudeDegrees * toRadians;
    const double deltaLongitude = longitude - viewLongitude;
    const double cosineLatitude = std::cos(latitude);
    const double sineLatitude = std::sin(latitude);
    const double cosineViewLatitude = std::cos(viewLatitude);
    const double sineViewLatitude = std::sin(viewLatitude);
    const double visibleDepth = sineLatitude * sineViewLatitude +
        cosineLatitude * cosineViewLatitude * std::cos(deltaLongitude);
    if (visibleDepth <= 0.0) return std::nullopt;
    const double x = cosineLatitude * std::sin(deltaLongitude);
    const double y = sineLatitude * cosineViewLatitude -
        cosineLatitude * std::cos(deltaLongitude) * sineViewLatitude;
    return QPointF(diskRadiusPixels * x, -diskRadiusPixels * y);
}

bool shouldUseLunarFeatureCalibration(
    bool moonTarget, bool featureCalibrationValid,
    bool explicitCurrentFrameOverride, bool hasSolvedField) noexcept
{
    return moonTarget && featureCalibrationValid &&
        (explicitCurrentFrameOverride || !hasSolvedField);
}

LunarReferenceRegistrationResult registerLunarReference(
    const QImage& sourceImage, const QPointF& lunarCenterPixels,
    double lunarRadiusPixels, const QImage& referenceImage,
    double referenceNorthClockwiseDegrees, bool mirrored,
    double expectedRadiusPixels)
{
    LunarReferenceRegistrationResult result;
    if (sourceImage.isNull() || referenceImage.isNull() ||
        lunarRadiusPixels < 16.0) return result;

    const auto localImage = normalizedLocalImage(
        sourceImage, lunarCenterPixels, lunarRadiusPixels, kGeometryMapSize);
    const auto local = featureMap(localImage, true, kGeometryMapSize);
    const auto reference = featureMap(
        referenceImage, false, kGeometryMapSize);
    result.visibleFraction = std::clamp(local.validFraction, 0.0, 1.0);
    if (result.visibleFraction < 0.025) return result;

    struct Candidate {
        double angle{};
        bool mirrored{};
        double geometryScale{1.0};
        double geometryShiftX{};
        double geometryShiftY{};
        Correlation correlation;
    };
    const auto plausibleGeometry = [lunarRadiusPixels, expectedRadiusPixels](
                                      double scale, double shiftX,
                                      double shiftY) {
        // The visible limb may be only a short arc, so its extrapolated full
        // circle is a seed rather than ground truth.  Permit a real similarity
        // transform, while retaining broad safety bounds against unrelated
        // texture matches.
        if (scale < 0.72 || scale > 1.35 ||
            std::hypot(shiftX, shiftY) > 0.30) return false;
        const double fittedRadius = lunarRadiusPixels / scale;
        return expectedRadiusPixels <= 0.0 ||
            (fittedRadius >= expectedRadiusPixels * 0.75 &&
             fittedRadius <= expectedRadiusPixels * 1.25);
    };
    std::vector<Candidate> coarse;
    Candidate best;
    for (int angle = -180; angle < 180; angle += 3) {
        Candidate candidate{static_cast<double>(angle), mirrored,
                            1.0, 0.0, 0.0,
                            correlation(local, reference, angle, mirrored)};
        coarse.push_back(candidate);
        if (candidate.correlation.score > best.correlation.score) {
            best = candidate;
        }
    }
    const double coarseBestAngle = best.angle;
    for (int step = -20; step <= 20; ++step) {
        const double angle = coarseBestAngle + step * 0.15;
        const auto refined = correlation(
            local, reference, angle, best.mirrored,
            best.geometryScale, best.geometryShiftX, best.geometryShiftY);
        if (refined.score > best.correlation.score) {
            best = {angle, best.mirrored, best.geometryScale,
                    best.geometryShiftX, best.geometryShiftY, refined};
        }
    }

    double initialRunnerUp = -1.0;
    for (const auto& candidate : coarse) {
        const double separation = std::abs(signedDegrees(
            candidate.angle - best.angle));
        if (separation >= 15.0) {
            initialRunnerUp = std::max(
                initialRunnerUp, candidate.correlation.score);
        }
    }
    const bool orientationAlreadyUnique =
        best.correlation.score >= 0.16 &&
        best.correlation.score - initialRunnerUp >= 0.05;

    // A short visible limb gives a very good local arc but its extrapolated
    // full-disc centre and radius can still be a few pixels off.  Do not refine
    // only the initially strongest rotation: on a small patch, a wrong angle
    // can briefly win until centre/scale are corrected. Preserve separated
    // angular hypotheses, fit geometry for each, and only then choose the
    // winning orientation. Mirror state is a user-supplied camera property and
    // is never guessed from image texture.
    std::ranges::sort(coarse, [](const Candidate& left, const Candidate& right) {
        return left.correlation.score > right.correlation.score;
    });
    std::vector<Candidate> seeds{best};
    if (!orientationAlreadyUnique) {
        for (const auto& candidate : coarse) {
            const bool duplicate = std::ranges::any_of(
                seeds, [&candidate](const Candidate& existing) {
                    return std::abs(signedDegrees(
                            existing.angle - candidate.angle)) < 12.0;
                });
            if (!duplicate) seeds.push_back(candidate);
            if (seeds.size() >= 14) break;
        }
    }

    Candidate geometryBest = best;
    std::vector<Candidate> fittedSeeds;
    fittedSeeds.reserve(seeds.size());
    const int coarseGeometryExtent = orientationAlreadyUnique ? 4 : 3;
    const double coarseGeometryStep = orientationAlreadyUnique ? 0.015 : 0.020;
    for (std::size_t seedIndex = 0; seedIndex < seeds.size(); ++seedIndex) {
        const auto& seed = seeds[seedIndex];
        Candidate fitted = seed;
        // For a reasonably large local field, determine the complete
        // similarity transform from surface texture instead of forcing the
        // short-arc limb estimate to define image scale.  One broad pass is
        // sufficient: a later global angle election and coordinate descent
        // remove coupling between scale, translation and rotation.
        if (seedIndex == 0 && result.visibleFraction >= 0.08) {
            for (int scaleStep = 0; scaleStep <= 18; ++scaleStep) {
                const double scale = 0.80 + scaleStep * 0.025;
                for (int shiftYStep = -4; shiftYStep <= 4; ++shiftYStep) {
                    for (int shiftXStep = -4; shiftXStep <= 4; ++shiftXStep) {
                        const double shiftX = shiftXStep * 0.045;
                        const double shiftY = shiftYStep * 0.045;
                        if (!plausibleGeometry(scale, shiftX, shiftY)) continue;
                        const auto compared = correlation(
                            local, reference, seed.angle, seed.mirrored,
                            scale, shiftX, shiftY);
                        if (compared.score > fitted.correlation.score) {
                            fitted = {seed.angle, seed.mirrored, scale,
                                      shiftX, shiftY, compared};
                        }
                    }
                }
            }
        }
        const Candidate geometrySeed = fitted;
        for (int shiftYStep = -coarseGeometryExtent;
             shiftYStep <= coarseGeometryExtent; ++shiftYStep) {
            for (int shiftXStep = -coarseGeometryExtent;
                 shiftXStep <= coarseGeometryExtent; ++shiftXStep) {
                for (int scaleStep = -coarseGeometryExtent;
                     scaleStep <= coarseGeometryExtent; ++scaleStep) {
                    const double shiftX = geometrySeed.geometryShiftX +
                        shiftXStep * coarseGeometryStep;
                    const double shiftY = geometrySeed.geometryShiftY +
                        shiftYStep * coarseGeometryStep;
                    const double scale = geometrySeed.geometryScale +
                        scaleStep * coarseGeometryStep;
                    if (!plausibleGeometry(scale, shiftX, shiftY)) continue;
                    const auto refined = correlation(
                        local, reference, seed.angle, seed.mirrored,
                        scale, shiftX, shiftY);
                    if (refined.score > fitted.correlation.score) {
                        fitted = {seed.angle, seed.mirrored, scale,
                                  shiftX, shiftY, refined};
                    }
                }
            }
        }
        fittedSeeds.push_back(fitted);
        if (fitted.correlation.score > geometryBest.correlation.score) {
            geometryBest = fitted;
        }
    }
    best = geometryBest;
    geometryBest = best;
    for (int shiftYStep = -5; shiftYStep <= 5; ++shiftYStep) {
        for (int shiftXStep = -5; shiftXStep <= 5; ++shiftXStep) {
            for (int scaleStep = -5; scaleStep <= 5; ++scaleStep) {
                const double shiftX = best.geometryShiftX + shiftXStep * 0.003;
                const double shiftY = best.geometryShiftY + shiftYStep * 0.003;
                const double scale = best.geometryScale + scaleStep * 0.003;
                if (!plausibleGeometry(scale, shiftX, shiftY)) continue;
                const auto refined = correlation(
                    local, reference, best.angle, best.mirrored,
                    scale, shiftX, shiftY);
                if (refined.score > geometryBest.correlation.score) {
                    geometryBest = {best.angle, best.mirrored, scale,
                                    shiftX, shiftY, refined};
                }
            }
        }
    }
    best = geometryBest;
    const double geometryBestAngle = best.angle;
    for (int step = -25; step <= 25; ++step) {
        const double angle = geometryBestAngle + step * 0.10;
        const auto refined = correlation(
            local, reference, angle, best.mirrored,
            best.geometryScale, best.geometryShiftX, best.geometryShiftY);
        if (refined.score > best.correlation.score) {
            best.angle = angle;
            best.correlation = refined;
        }
    }

    geometryBest = best;
    for (int shiftYStep = -3; shiftYStep <= 3; ++shiftYStep) {
        for (int shiftXStep = -3; shiftXStep <= 3; ++shiftXStep) {
            for (int scaleStep = -3; scaleStep <= 3; ++scaleStep) {
                const double shiftX = best.geometryShiftX + shiftXStep * 0.002;
                const double shiftY = best.geometryShiftY + shiftYStep * 0.002;
                const double scale = best.geometryScale + scaleStep * 0.002;
                if (!plausibleGeometry(scale, shiftX, shiftY)) continue;
                const auto refined = correlation(
                    local, reference, best.angle, best.mirrored,
                    scale, shiftX, shiftY);
                if (refined.score > geometryBest.correlation.score) {
                    geometryBest = {best.angle, best.mirrored, scale,
                                    shiftX, shiftY, refined};
                }
            }
        }
    }
    best = geometryBest;
    const double finalAngleCenter = best.angle;
    for (int step = -16; step <= 16; ++step) {
        const double angle = finalAngleCenter + step * 0.05;
        const auto refined = correlation(
            local, reference, angle, best.mirrored,
            best.geometryScale, best.geometryShiftX, best.geometryShiftY);
        if (refined.score > best.correlation.score) {
            best.angle = angle;
            best.correlation = refined;
        }
    }
    geometryBest = best;
    for (int shiftYStep = -4; shiftYStep <= 4; ++shiftYStep) {
        for (int shiftXStep = -4; shiftXStep <= 4; ++shiftXStep) {
            for (int scaleStep = -4; scaleStep <= 4; ++scaleStep) {
                const double shiftX = best.geometryShiftX + shiftXStep * 0.001;
                const double shiftY = best.geometryShiftY + shiftYStep * 0.001;
                const double scale = best.geometryScale + scaleStep * 0.001;
                if (!plausibleGeometry(scale, shiftX, shiftY)) continue;
                const auto refined = correlation(
                    local, reference, best.angle, best.mirrored,
                    scale, shiftX, shiftY);
                if (refined.score > geometryBest.correlation.score) {
                    geometryBest = {best.angle, best.mirrored, scale,
                                    shiftX, shiftY, refined};
                }
            }
        }
    }
    best = geometryBest;

    // Geometry and rotation are coupled for a small lunar patch: correcting
    // the extrapolated full-disc centre/radius can make a different coarse
    // orientation score higher than the seed that originally looked unique.
    // The old implementation noticed that stronger orientation only while
    // calculating the runner-up, but never promoted it to the result.  Run a
    // final global orientation/geometry coordinate descent so the returned
    // angle is actually the strongest solution at the refined geometry.
    const auto refineAngle = [&](Candidate candidate) {
        const double coarseCenter = candidate.angle;
        for (int step = -30; step <= 30; ++step) {
            const double angle = coarseCenter + step * 0.10;
            const auto refined = correlation(
                local, reference, angle, candidate.mirrored,
                candidate.geometryScale, candidate.geometryShiftX,
                candidate.geometryShiftY);
            if (refined.score > candidate.correlation.score) {
                candidate.angle = angle;
                candidate.correlation = refined;
            }
        }
        const double fineCenter = candidate.angle;
        for (int step = -12; step <= 12; ++step) {
            const double angle = fineCenter + step * 0.025;
            const auto refined = correlation(
                local, reference, angle, candidate.mirrored,
                candidate.geometryScale, candidate.geometryShiftX,
                candidate.geometryShiftY);
            if (refined.score > candidate.correlation.score) {
                candidate.angle = angle;
                candidate.correlation = refined;
            }
        }
        return candidate;
    };
    const auto refineGeometry = [&](Candidate candidate, double stepSize) {
        Candidate refinedBest = candidate;
        for (int shiftYStep = -4; shiftYStep <= 4; ++shiftYStep) {
            for (int shiftXStep = -4; shiftXStep <= 4; ++shiftXStep) {
                for (int scaleStep = -4; scaleStep <= 4; ++scaleStep) {
                    const double shiftX = candidate.geometryShiftX +
                        shiftXStep * stepSize;
                    const double shiftY = candidate.geometryShiftY +
                        shiftYStep * stepSize;
                    const double scale = candidate.geometryScale +
                        scaleStep * stepSize;
                    if (!plausibleGeometry(scale, shiftX, shiftY)) continue;
                    const auto refined = correlation(
                        local, reference, candidate.angle,
                        candidate.mirrored, scale, shiftX, shiftY);
                    if (refined.score > refinedBest.correlation.score) {
                        refinedBest = {candidate.angle, candidate.mirrored,
                                       scale, shiftX, shiftY, refined};
                    }
                }
            }
        }
        return refinedBest;
    };
    for (int pass = 0; pass < 2; ++pass) {
        Candidate globalBest = best;
        for (int angle = -180; angle < 180; angle += 3) {
            const auto compared = correlation(
                local, reference, angle, mirrored,
                best.geometryScale, best.geometryShiftX,
                best.geometryShiftY);
            if (compared.score > globalBest.correlation.score) {
                globalBest = {static_cast<double>(angle), mirrored,
                              best.geometryScale, best.geometryShiftX,
                              best.geometryShiftY, compared};
            }
        }
        best = refineAngle(globalBest);
        best = refineGeometry(best, pass == 0 ? 0.002 : 0.00075);
    }
    best = refineAngle(best);

    // Once the limb geometry is fixed, solve rotation again on a denser map.
    // Running the complete centre/radius grid at this resolution is needlessly
    // expensive; an angle-only pass retains twice the linear detail and stops
    // the compact geometry map from quantising a small residual angle.
    const auto angleLocalImage = normalizedLocalImage(
        sourceImage, lunarCenterPixels, lunarRadiusPixels, kAngleMapSize);
    const auto angleLocal = featureMap(angleLocalImage, true, kAngleMapSize);
    const auto angleReference = featureMap(
        referenceImage, false, kAngleMapSize);
    Candidate angleBest = best;
    angleBest.correlation = correlation(
        angleLocal, angleReference, angleBest.angle, angleBest.mirrored,
        angleBest.geometryScale, angleBest.geometryShiftX,
        angleBest.geometryShiftY);
    // The compact map is deliberately used for the global search, but a
    // 184-pixel geometry map can still leave several sensor pixels of centre
    // or radius error on a 3500-pixel frame.  On a small lunar patch that
    // residual presents visually as a rotation error near the limb.  Refine
    // the complete similarity transform on the dense map, alternating it with
    // a local angle solve, so scale/translation cannot be mistaken for angle.
    const auto refineDenseAngle = [&](Candidate candidate) {
        const double center = candidate.angle;
        for (int step = -30; step <= 30; ++step) {
            const double angle = center + step * 0.05;
            const auto compared = correlation(
                angleLocal, angleReference, angle, candidate.mirrored,
                candidate.geometryScale, candidate.geometryShiftX,
                candidate.geometryShiftY);
            if (compared.score > candidate.correlation.score) {
                candidate.angle = angle;
                candidate.correlation = compared;
            }
        }
        return candidate;
    };
    const auto refineDenseGeometry = [&](Candidate candidate,
                                         double stepSize) {
        Candidate refinedBest = candidate;
        for (int shiftYStep = -2; shiftYStep <= 2; ++shiftYStep) {
            for (int shiftXStep = -2; shiftXStep <= 2; ++shiftXStep) {
                for (int scaleStep = -2; scaleStep <= 2; ++scaleStep) {
                    const double shiftX = candidate.geometryShiftX +
                        shiftXStep * stepSize;
                    const double shiftY = candidate.geometryShiftY +
                        shiftYStep * stepSize;
                    const double scale = candidate.geometryScale +
                        scaleStep * stepSize;
                    if (!plausibleGeometry(scale, shiftX, shiftY)) continue;
                    const auto compared = correlation(
                        angleLocal, angleReference, candidate.angle,
                        candidate.mirrored, scale, shiftX, shiftY);
                    if (compared.score > refinedBest.correlation.score) {
                        refinedBest = {candidate.angle, candidate.mirrored,
                                       scale, shiftX, shiftY, compared};
                    }
                }
            }
        }
        return refinedBest;
    };
    angleBest = refineDenseAngle(angleBest);
    const auto patchRefinement = refineSimilarityFromFeaturePatches(
        angleLocal, angleReference, angleBest.angle, angleBest.mirrored,
        angleBest.geometryScale, angleBest.geometryShiftX,
        angleBest.geometryShiftY);
    result.matchedFeaturePatches = patchRefinement.matches;
    result.meanFeaturePatchScore = patchRefinement.meanPatchScore;
    bool patchAccepted = false;
    if (patchRefinement.valid) {
        Candidate patchCandidate{
            patchRefinement.angleDegrees, angleBest.mirrored,
            patchRefinement.scale, patchRefinement.shiftX,
            patchRefinement.shiftY,
            correlation(angleLocal, angleReference,
                        patchRefinement.angleDegrees, angleBest.mirrored,
                        patchRefinement.scale, patchRefinement.shiftX,
                        patchRefinement.shiftY)};
        // Patch correspondences provide a geometric proposal.  Accept it only
        // if the full visible surface also improves, preventing a handful of
        // repeated crater rims from pulling the solution away.
        if (patchCandidate.correlation.score >
            angleBest.correlation.score + 0.002) {
            angleBest = patchCandidate;
            patchAccepted = true;
        }
    }
    if (patchAccepted) {
        // The least-squares fit already combines many independent patches and
        // is sub-pixel in aggregate.  Only polish its angle; another full 3-D
        // dense grid adds noticeable UI latency without improving the actual
        // landmark overlay.
        angleBest = refineDenseAngle(angleBest);
    } else {
        // Low-texture or strongly processed frames may not provide enough
        // unique patch correspondences.  Retain the slower dense correlation
        // fallback for those cases.
        for (const double stepSize : {0.002, 0.0007, 0.00025}) {
            angleBest = refineDenseGeometry(angleBest, stepSize);
            angleBest = refineDenseAngle(angleBest);
        }
    }
    // Preserve the globally selected compact-map basin.  On a 10-15% lunar
    // patch, a dense global scan can give a false 90-degree peak from repeated
    // crater/high-pass structure even though the broad solution is correct.
    // The dense map is therefore a local sub-degree polish, not a second
    // global orientation election.
    const double denseCoarseCenter = angleBest.angle;
    for (int step = -30; step <= 30; ++step) {
        const double angle = denseCoarseCenter + step * 0.10;
        const auto compared = correlation(
            angleLocal, angleReference, angle, mirrored,
            best.geometryScale, best.geometryShiftX, best.geometryShiftY);
        if (compared.score > angleBest.correlation.score) {
            angleBest.angle = angle;
            angleBest.correlation = compared;
        }
    }
    const double denseFineCenter = angleBest.angle;
    for (int step = -16; step <= 16; ++step) {
        const double angle = denseFineCenter + step * 0.025;
        const auto compared = correlation(
            angleLocal, angleReference, angle, mirrored,
            best.geometryScale, best.geometryShiftX, best.geometryShiftY);
        if (compared.score > angleBest.correlation.score) {
            angleBest.angle = angle;
            angleBest.correlation = compared;
        }
    }
    best.angle = angleBest.angle;
    best.geometryScale = angleBest.geometryScale;
    best.geometryShiftX = angleBest.geometryShiftX;
    best.geometryShiftY = angleBest.geometryShiftY;
    best.correlation = correlation(
        local, reference, best.angle, best.mirrored,
        best.geometryScale, best.geometryShiftX, best.geometryShiftY);
    // Confidence and uniqueness must come from the same global search domain;
    // keep the compact-map score while using only the dense-map angle.

    double runnerUp = -1.0;
    for (const auto& candidate : fittedSeeds) {
        const double separation = std::abs(signedDegrees(
            candidate.angle - best.angle));
        if (separation >= 15.0) {
            runnerUp = std::max(runnerUp, candidate.correlation.score);
        }
    }
    for (const auto& candidate : coarse) {
        const double separation = std::abs(signedDegrees(
            candidate.angle - best.angle));
        if (separation >= 15.0) {
            runnerUp = std::max(runnerUp, correlation(
                local, reference, candidate.angle, candidate.mirrored,
                best.geometryScale, best.geometryShiftX,
                best.geometryShiftY).score);
        }
    }
    // A runner-up is a diagnostic alternative, never a better solution.  A
    // higher value here means a future change has again failed to promote the
    // strongest global orientation.
    runnerUp = std::min(runnerUp, best.correlation.score);
    result.rawReferenceRotationDegrees = signedDegrees(best.angle);
    result.mirrored = best.mirrored;
    result.score = best.correlation.score;
    result.runnerUpScore = runnerUp;
    result.ambiguityMargin = best.correlation.score - runnerUp;
    result.comparedSamples = best.correlation.samples;
    result.radiusCorrectionScale = 1.0 / best.geometryScale;
    result.centerCorrectionNormalized = QPointF(
        -best.geometryShiftX / best.geometryScale,
        -best.geometryShiftY / best.geometryScale);
    result.refinedLunarRadiusPixels =
        lunarRadiusPixels * result.radiusCorrectionScale;
    result.refinedLunarCenterPixels = lunarCenterPixels + QPointF(
        result.centerCorrectionNormalized.x() * lunarRadiusPixels,
        result.centerCorrectionNormalized.y() * lunarRadiusPixels);
    result.northClockwiseDegrees = signedDegrees(
        best.mirrored
            ? best.angle - referenceNorthClockwiseDegrees
            : best.angle + referenceNorthClockwiseDegrees);
    const double minimumScore = result.visibleFraction < 0.18 ? 0.16 : 0.12;
    const double minimumMargin = result.visibleFraction < 0.18 ? 0.025 : 0.018;
    // A small corner of the Moon can correlate weakly at a geometrically
    // wrong place with no independently matching crater patches.  The real
    // 2026-09-25 mosaic contains such a frame: score 0.21 and a seemingly
    // unique angle, yet its centre is hundreds of pixels wrong.  Do not
    // promote that weak global peak to a calibrated rotation/scale.  Strong
    // broad correlation or several independent surface patches are required.
    const bool textureConsensus =
        (result.matchedFeaturePatches >= 6 &&
         result.meanFeaturePatchScore >= 0.35 &&
         result.score >= 0.25) ||
        (result.score >= 0.55 && result.ambiguityMargin >= 0.10);
    result.valid = result.comparedSamples >= 180 &&
                   result.score >= minimumScore &&
                   result.ambiguityMargin >= minimumMargin &&
                   textureConsensus &&
                   (expectedRadiusPixels <= 0.0 ||
                    (result.refinedLunarRadiusPixels >=
                         expectedRadiusPixels * 0.75 &&
                     result.refinedLunarRadiusPixels <=
                         expectedRadiusPixels * 1.25));
    return result;
}

} // namespace planetcapture::ui
