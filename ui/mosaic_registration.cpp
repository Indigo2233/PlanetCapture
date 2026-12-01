#include "mosaic_registration.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace planetcapture::ui {

MosaicTranslationRegistration registerMosaicTranslation(
    const QImage& firstImage, const QImage& secondImage,
    const MosaicRegistrationHint& hint)
{
    if (firstImage.isNull() || secondImage.isNull()) return {};
    constexpr int workWidth = 128;
    constexpr int workHeight = 128;
    const auto first = firstImage.convertToFormat(QImage::Format_Grayscale8)
                           .scaled(workWidth, workHeight, Qt::IgnoreAspectRatio,
                                   Qt::SmoothTransformation);
    const auto second = secondImage.convertToFormat(QImage::Format_Grayscale8)
                            .scaled(workWidth, workHeight, Qt::IgnoreAspectRatio,
                                    Qt::SmoothTransformation);

    const auto evaluate = [&](int dx, int dy) {
        double firstSum = 0.0;
        double secondSum = 0.0;
        double firstSquared = 0.0;
        double secondSquared = 0.0;
        double product = 0.0;
        int samples = 0;
        for (int y = 2; y < workHeight - 2; y += 2) {
            const int secondY = y - dy;
            if (secondY < 2 || secondY >= workHeight - 2) continue;
            const auto* firstLine = first.constScanLine(y);
            const auto* secondLine = second.constScanLine(secondY);
            for (int x = 2; x < workWidth - 2; x += 2) {
                const int secondX = x - dx;
                if (secondX < 2 || secondX >= workWidth - 2) continue;
                const double a = firstLine[x];
                const double b = secondLine[secondX];
                firstSum += a;
                secondSum += b;
                firstSquared += a * a;
                secondSquared += b * b;
                product += a * b;
                ++samples;
            }
        }
        if (samples < 220) return std::pair{-2.0, 0.0};
        const double firstVariance = firstSquared - firstSum * firstSum / samples;
        const double secondVariance = secondSquared - secondSum * secondSum / samples;
        if (firstVariance < 100.0 || secondVariance < 100.0) {
            return std::pair{-2.0, 0.0};
        }
        const double correlation =
            (product - firstSum * secondSum / samples) /
            std::sqrt(firstVariance * secondVariance);
        const double overlap = static_cast<double>(samples) /
            ((workWidth / 2.0 - 2.0) * (workHeight / 2.0 - 2.0));
        return std::pair{correlation, overlap};
    };

    int bestX = 0;
    int bestY = 0;
    double bestScore = -2.0;
    double bestOverlap = 0.0;
    double bestRanked = -std::numeric_limits<double>::infinity();
    int rawBestX = 0;
    int rawBestY = 0;
    double rawBestScore = -2.0;
    constexpr int maximumShift = 108;
    auto consider = [&](int x, int y) {
        const auto [score, overlap] = evaluate(x, y);
        if (score > rawBestScore) {
            rawBestScore = score;
            rawBestX = x;
            rawBestY = y;
        }
        const QPointF displacement(
            x * firstImage.width() / static_cast<double>(workWidth),
            y * firstImage.height() / static_cast<double>(workHeight));
        // Prefer substantial overlap when two placements have nearly the
        // same correlation; tiny bright arcs otherwise create false peaks.
        double ranked = score + std::min(0.70, overlap) * 0.22;
        const double tolerance = std::max(1.0, hint.tolerancePixels);
        if (hint.expectedDisplacementPixels) {
            const double delta = std::hypot(
                displacement.x() - hint.expectedDisplacementPixels->x(),
                displacement.y() - hint.expectedDisplacementPixels->y());
            ranked -= 0.32 * std::min(4.0, delta / tolerance);
        } else if (hint.expectedMagnitudePixels >= 0.0) {
            const double delta = std::abs(std::hypot(displacement.x(),
                                                     displacement.y()) -
                                          hint.expectedMagnitudePixels);
            ranked -= 0.32 * std::min(4.0, delta / tolerance);
        }
        if (ranked > bestRanked) {
            bestRanked = ranked;
            bestScore = score;
            bestOverlap = overlap;
            bestX = x;
            bestY = y;
        }
    };
    for (int y = -maximumShift; y <= maximumShift; y += 2) {
        for (int x = -maximumShift; x <= maximumShift; x += 2) consider(x, y);
    }
    const int coarseX = bestX;
    const int coarseY = bestY;
    for (int y = coarseY - 5; y <= coarseY + 5; ++y) {
        for (int x = coarseX - 5; x <= coarseX + 5; ++x) {
            if (std::abs(x) <= maximumShift && std::abs(y) <= maximumShift) {
                consider(x, y);
            }
        }
    }
    // The broad 128-pixel search is intentionally cheap, but its quantisation
    // is 28 sensor pixels on a 3536-pixel camera.  Refine around that answer
    // at 512 pixels, using only illuminated/structured pixels.  With a tiny
    // lunar limb in one corner, black sky otherwise dominates both the score
    // and the inferred shift despite a superficially excellent correlation.
    constexpr int fineSize = 512;
    const auto fineFirst = firstImage.convertToFormat(QImage::Format_Grayscale8)
        .scaled(fineSize, fineSize, Qt::IgnoreAspectRatio,
                Qt::SmoothTransformation);
    const auto fineSecond = secondImage.convertToFormat(QImage::Format_Grayscale8)
        .scaled(fineSize, fineSize, Qt::IgnoreAspectRatio,
                Qt::SmoothTransformation);
    const auto foregroundThreshold = [](const QImage& image) {
        std::array<int, 256> histogram{};
        for (int y = 0; y < image.height(); y += 3) {
            const auto* row = image.constScanLine(y);
            for (int x = 0; x < image.width(); x += 3) ++histogram[row[x]];
        }
        const int total = ((image.width() + 2) / 3) *
            ((image.height() + 2) / 3);
        const auto percentile = [&](int numerator, int denominator) {
            int count = 0;
            for (int level = 0; level < 256; ++level) {
                count += histogram[static_cast<std::size_t>(level)];
                if (count * denominator >= total * numerator) return level;
            }
            return 255;
        };
        const int background = percentile(5, 100);
        const int highlight = percentile(99, 100);
        return std::clamp(background + std::max(2,
            (highlight - background) / 25), 2, 250);
    };
    const int firstThreshold = foregroundThreshold(fineFirst);
    const int secondThreshold = foregroundThreshold(fineSecond);
    const auto foregroundSamples = [](const QImage& image, int threshold) {
        int count = 0;
        for (int y = 5; y < image.height() - 5; y += 3) {
            const auto* row = image.constScanLine(y);
            for (int x = 5; x < image.width() - 5; x += 3)
                count += row[x] > threshold;
        }
        return count;
    };
    const int availableForeground = std::min(
        foregroundSamples(fineFirst, firstThreshold),
        foregroundSamples(fineSecond, secondThreshold));
    const auto evaluateFine = [&](int dx, int dy) {
        double firstSum = 0.0;
        double secondSum = 0.0;
        double firstSquared = 0.0;
        double secondSquared = 0.0;
        double product = 0.0;
        int samples = 0;
        for (int y = 5; y < fineSize - 5; y += 3) {
            const int secondY = y - dy;
            if (secondY < 5 || secondY >= fineSize - 5) continue;
            const auto* firstRow = fineFirst.constScanLine(y);
            const auto* secondRow = fineSecond.constScanLine(secondY);
            for (int x = 5; x < fineSize - 5; x += 3) {
                const int secondX = x - dx;
                if (secondX < 5 || secondX >= fineSize - 5) continue;
                const double a = firstRow[x];
                const double b = secondRow[secondX];
                if (a <= firstThreshold || b <= secondThreshold) continue;
                firstSum += a;
                secondSum += b;
                firstSquared += a * a;
                secondSquared += b * b;
                product += a * b;
                ++samples;
            }
        }
        if (samples < 45 || availableForeground < 45)
            return std::pair{-2.0, 0.0};
        const double firstVariance = firstSquared -
            firstSum * firstSum / samples;
        const double secondVariance = secondSquared -
            secondSum * secondSum / samples;
        if (firstVariance < 100.0 || secondVariance < 100.0)
            return std::pair{-2.0, 0.0};
        const double score = (product - firstSum * secondSum / samples) /
            std::sqrt(firstVariance * secondVariance);
        const double overlap = static_cast<double>(samples) /
            availableForeground;
        return std::pair{score, overlap};
    };
    int fineX = bestX * (fineSize / workWidth);
    int fineY = bestY * (fineSize / workHeight);
    double fineRank = -std::numeric_limits<double>::infinity();
    double fineScore = -2.0;
    double fineOverlap = 0.0;
    const auto refineAround = [&](int seedX, int seedY) {
    for (int y = seedY - 12; y <= seedY + 12; ++y) {
        for (int x = seedX - 12; x <= seedX + 12; ++x) {
            const auto [score, overlap] = evaluateFine(x, y);
            if (score < -1.0) continue;
            const QPointF sensorDisplacement(
                x * firstImage.width() / static_cast<double>(fineSize),
                y * firstImage.height() / static_cast<double>(fineSize));
            double ranked = score + std::min(1.0, overlap) * 0.12;
            const double tolerance = std::max(1.0, hint.tolerancePixels);
            if (hint.expectedDisplacementPixels) {
                ranked -= 0.08 * std::min(4.0, std::hypot(
                    sensorDisplacement.x() -
                        hint.expectedDisplacementPixels->x(),
                    sensorDisplacement.y() -
                        hint.expectedDisplacementPixels->y()) / tolerance);
            } else if (hint.expectedMagnitudePixels >= 0.0) {
                ranked -= 0.08 * std::min(4.0, std::abs(
                    std::hypot(sensorDisplacement.x(),
                               sensorDisplacement.y()) -
                    hint.expectedMagnitudePixels) / tolerance);
            }
            if (ranked > fineRank) {
                fineRank = ranked;
                fineScore = score;
                fineOverlap = overlap;
                fineX = x;
                fineY = y;
            }
        }
    }
    };
    refineAround(fineX, fineY);
    if (rawBestX != bestX || rawBestY != bestY)
        refineAround(rawBestX * (fineSize / workWidth),
                     rawBestY * (fineSize / workHeight));
    if (fineScore >= -1.0) {
        bestScore = fineScore;
        bestOverlap = fineOverlap;
    }
    const QPointF displacement(
        fineScore >= -1.0
            ? fineX * firstImage.width() / static_cast<double>(fineSize)
            : bestX * firstImage.width() / static_cast<double>(workWidth),
        fineScore >= -1.0
            ? fineY * firstImage.height() / static_cast<double>(fineSize)
            : bestY * firstImage.height() / static_cast<double>(workHeight));
    bool hintSatisfied = true;
    if (hint.expectedDisplacementPixels &&
        std::isfinite(hint.tolerancePixels)) {
        hintSatisfied = std::hypot(
            displacement.x() - hint.expectedDisplacementPixels->x(),
            displacement.y() - hint.expectedDisplacementPixels->y()) <=
            hint.tolerancePixels;
    } else if (hint.expectedMagnitudePixels >= 0.0 &&
               std::isfinite(hint.tolerancePixels)) {
        hintSatisfied = std::abs(std::hypot(displacement.x(), displacement.y()) -
                                 hint.expectedMagnitudePixels) <=
                        hint.tolerancePixels;
    }
    // Mount-rate calibration from a very thin lunar crescent can be off by a
    // large factor. A broad, nearly identical foreground match is stronger
    // evidence than that movement prediction; keep the real measured shift
    // and let the mosaic plan adapt instead of reversing the mount.
    const bool strongTexture = bestScore >= 0.82 && bestOverlap >= 0.35 &&
        std::abs(displacement.x()) <= firstImage.width() * 0.48 &&
        std::abs(displacement.y()) <= firstImage.height() * 0.48;
    return {
        displacement,
        bestScore,
        bestOverlap,
        std::isfinite(bestScore) && bestScore >= 0.12 && bestOverlap >= 0.10 &&
            (hintSatisfied || strongTexture),
    };
}

} // namespace planetcapture::ui
