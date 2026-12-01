#include "planetcapture/core/frame_analyzer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace planetcapture {
namespace {

struct PixelSample {
    double luma{};
    double red{};
    double green{};
    double blue{};
    double maximumChannel{};
};

PixelSample readPixel(const Frame& frame, std::uint32_t x, std::uint32_t y)
{
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(frame.data->data());
    const auto row = static_cast<std::size_t>(y) * frame.descriptor.strideBytes;
    const auto format = frame.descriptor.pixelFormat;
    if (format == PixelFormat::Mono8 || format == PixelFormat::Raw8) {
        const double value = bytes[row + x];
        return {value, value, value, value, value};
    }
    if (format == PixelFormat::Mono16 || format == PixelFormat::Raw16) {
        const auto offset = row + static_cast<std::size_t>(x) * 2U;
        const auto value16 = static_cast<std::uint16_t>(bytes[offset]) |
                             (static_cast<std::uint16_t>(bytes[offset + 1U]) << 8U);
        const double value = static_cast<double>(value16) / 257.0;
        return {value, value, value, value, value};
    }

    const auto offset = row + static_cast<std::size_t>(x) * 3U;
    const bool bgr = format == PixelFormat::Bgr24;
    const double red = bytes[offset + (bgr ? 2U : 0U)];
    const double green = bytes[offset + 1U];
    const double blue = bytes[offset + (bgr ? 0U : 2U)];
    return {
        0.2126 * red + 0.7152 * green + 0.0722 * blue,
        red,
        green,
        blue,
        std::max({red, green, blue}),
    };
}

AnalysisRegion normalizedRegion(const Frame& frame, AnalysisRegion requested)
{
    if (requested.width == 0 || requested.height == 0) {
        return {0, 0, frame.descriptor.width, frame.descriptor.height};
    }
    requested.x = std::min(requested.x, frame.descriptor.width);
    requested.y = std::min(requested.y, frame.descriptor.height);
    requested.width = std::min(requested.width, frame.descriptor.width - requested.x);
    requested.height = std::min(requested.height, frame.descriptor.height - requested.y);
    return requested;
}

struct FittedCircle {
    double x{};
    double y{};
    double radius{};
    bool valid{};
};

FittedCircle fitCircle(const std::vector<std::pair<double, double>>& points)
{
    if (points.size() < 6) return {};
    double matrix[3][4]{};
    for (const auto& [x, y] : points) {
        const double squared = x * x + y * y;
        matrix[0][0] += x * x;
        matrix[0][1] += x * y;
        matrix[0][2] += x;
        matrix[0][3] -= x * squared;
        matrix[1][0] += x * y;
        matrix[1][1] += y * y;
        matrix[1][2] += y;
        matrix[1][3] -= y * squared;
        matrix[2][0] += x;
        matrix[2][1] += y;
        matrix[2][2] += 1.0;
        matrix[2][3] -= squared;
    }
    for (int column = 0; column < 3; ++column) {
        int pivot = column;
        for (int row = column + 1; row < 3; ++row) {
            if (std::abs(matrix[row][column]) > std::abs(matrix[pivot][column])) {
                pivot = row;
            }
        }
        if (std::abs(matrix[pivot][column]) < 1.0e-9) return {};
        if (pivot != column) {
            for (int item = column; item < 4; ++item) {
                std::swap(matrix[column][item], matrix[pivot][item]);
            }
        }
        const double divisor = matrix[column][column];
        for (int item = column; item < 4; ++item) matrix[column][item] /= divisor;
        for (int row = 0; row < 3; ++row) {
            if (row == column) continue;
            const double factor = matrix[row][column];
            for (int item = column; item < 4; ++item) {
                matrix[row][item] -= factor * matrix[column][item];
            }
        }
    }
    const double a = matrix[0][3];
    const double b = matrix[1][3];
    const double c = matrix[2][3];
    const double radiusSquared = (a * a + b * b) * 0.25 - c;
    if (!std::isfinite(radiusSquared) || radiusSquared <= 0.0) return {};
    const FittedCircle result{-a * 0.5, -b * 0.5,
                              std::sqrt(radiusSquared), true};
    return std::isfinite(result.x) && std::isfinite(result.y) &&
                   std::isfinite(result.radius)
        ? result : FittedCircle{};
}

double crossProduct(const std::pair<double, double>& origin,
                    const std::pair<double, double>& first,
                    const std::pair<double, double>& second)
{
    return (first.first - origin.first) * (second.second - origin.second) -
           (first.second - origin.second) * (second.first - origin.first);
}

std::vector<std::pair<double, double>> convexHull(
    std::vector<std::pair<double, double>> points)
{
    if (points.size() < 4) return points;
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    std::vector<std::pair<double, double>> hull;
    hull.reserve(points.size() * 2);
    for (const auto& point : points) {
        while (hull.size() >= 2 &&
               crossProduct(hull[hull.size() - 2], hull.back(), point) <= 0.0) {
            hull.pop_back();
        }
        hull.push_back(point);
    }
    const auto lowerSize = hull.size();
    for (auto iterator = points.rbegin() + 1; iterator != points.rend(); ++iterator) {
        while (hull.size() > lowerSize &&
               crossProduct(hull[hull.size() - 2], hull.back(), *iterator) <= 0.0) {
            hull.pop_back();
        }
        hull.push_back(*iterator);
    }
    if (!hull.empty()) hull.pop_back();
    return hull;
}

struct CircleFitQuality {
    double angularCoverage{};
    double rmsPixels{};
    bool reliable{};
};

CircleFitQuality circleFitQuality(
    const FittedCircle& circle,
    const std::vector<std::pair<double, double>>& points,
    double imageExtent,
    double minimumAngularCoverage = 0.16)
{
    if (!circle.valid || points.size() < 6 || circle.radius < 4.0 ||
        circle.radius > imageExtent * 4.0) return {};
    constexpr int angularBins = 72;
    std::array<bool, angularBins> occupied{};
    double squaredResidual = 0.0;
    std::size_t inliers = 0;
    const double residualLimit = std::max(2.5, circle.radius * 0.025);
    for (const auto& [x, y] : points) {
        const double residual = std::abs(
            std::hypot(x - circle.x, y - circle.y) - circle.radius);
        if (residual > residualLimit) continue;
        double angle = std::atan2(y - circle.y, x - circle.x);
        if (angle < 0.0) angle += 2.0 * std::numbers::pi;
        const int bin = std::clamp(
            static_cast<int>(angle / (2.0 * std::numbers::pi) * angularBins),
            0, angularBins - 1);
        occupied[static_cast<std::size_t>(bin)] = true;
        squaredResidual += residual * residual;
        ++inliers;
    }
    const double coverage = static_cast<double>(std::count(
        occupied.begin(), occupied.end(), true)) / angularBins;
    const double rms = inliers == 0
        ? std::numeric_limits<double>::infinity()
        : std::sqrt(squaredResidual / static_cast<double>(inliers));
    return {coverage, rms,
            inliers >= 6 && coverage >= minimumAngularCoverage &&
                rms <= std::max(2.0, circle.radius * 0.018)};
}

double median(std::vector<double> values)
{
    if (values.empty()) return 0.0;
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), middle, values.end());
    const double upper = *middle;
    if (values.size() % 2 != 0) return upper;
    const auto lower = std::max_element(values.begin(), middle);
    return (*lower + upper) * 0.5;
}

} // namespace

FrameAnalysis analyzeFrame(const Frame& frame, AnalysisRegion requestedRegion,
                           double objectThresholdFraction)
{
    FrameAnalysis result;
    result.sequence = frame.descriptor.sequence;
    result.frameWidth = frame.descriptor.width;
    result.frameHeight = frame.descriptor.height;
    if (!frame.data || frame.descriptor.width == 0 || frame.descriptor.height == 0) {
        return result;
    }
    if (!std::isfinite(objectThresholdFraction) || objectThresholdFraction < 0.01 ||
        objectThresholdFraction > 0.95) {
        throw std::invalid_argument(
            "Object detection threshold fraction must be between 0.01 and 0.95");
    }
    const auto required = static_cast<std::size_t>(frame.descriptor.strideBytes) *
                          frame.descriptor.height;
    if (frame.descriptor.strideBytes <
            frame.descriptor.width * bytesPerPixel(frame.descriptor.pixelFormat) ||
        frame.data->size() < required) {
        throw std::invalid_argument("Frame buffer is smaller than its descriptor");
    }

    const auto region = normalizedRegion(frame, requestedRegion);
    if (region.width == 0 || region.height == 0) {
        return result;
    }
    const auto regionPixels = static_cast<std::uint64_t>(region.width) * region.height;
    const auto sampleStride = static_cast<std::uint32_t>(std::max(
        1.0, std::ceil(std::sqrt(static_cast<double>(regionPixels) / 100'000.0))));

    double sum = 0.0;
    double sumSquares = 0.0;
    double minimum = 255.0;
    double maximum = 0.0;
    double gradientSum = 0.0;
    double strongestFeature = 0.0;
    std::uint64_t gradientSamples = 0;
    double redWeight = 0.0, redX = 0.0, redY = 0.0;
    double greenWeight = 0.0, greenX = 0.0, greenY = 0.0;
    double blueWeight = 0.0, blueX = 0.0, blueY = 0.0;

    for (std::uint32_t y = region.y; y < region.y + region.height; y += sampleStride) {
        for (std::uint32_t x = region.x; x < region.x + region.width; x += sampleStride) {
            const auto pixel = readPixel(frame, x, y);
            const auto bin = static_cast<std::size_t>(std::clamp(pixel.luma, 0.0, 255.0));
            ++result.histogram[bin];
            ++result.sampledPixels;
            sum += pixel.luma;
            sumSquares += pixel.luma * pixel.luma;
            minimum = std::min(minimum, pixel.luma);
            maximum = std::max(maximum, pixel.luma);
            if (pixel.maximumChannel >= 254.0) {
                result.saturatedFraction += 1.0;
            }

            redWeight += pixel.red;
            redX += pixel.red * x;
            redY += pixel.red * y;
            greenWeight += pixel.green;
            greenX += pixel.green * x;
            greenY += pixel.green * y;
            blueWeight += pixel.blue;
            blueX += pixel.blue * x;
            blueY += pixel.blue * y;

            if (x + sampleStride < region.x + region.width &&
                y + sampleStride < region.y + region.height) {
                const auto right = readPixel(frame, x + sampleStride, y).luma;
                const auto down = readPixel(frame, x, y + sampleStride).luma;
                const double dx = right - pixel.luma;
                const double dy = down - pixel.luma;
                gradientSum += (dx * dx + dy * dy) / (2.0 * 255.0 * 255.0);
                const double featureScore =
                    std::abs(dx * dy) + 0.25 * (dx * dx + dy * dy);
                if (featureScore > strongestFeature) {
                    strongestFeature = featureScore;
                    result.featureX = x + sampleStride * 0.5;
                    result.featureY = y + sampleStride * 0.5;
                }
                ++gradientSamples;
            }
        }
    }

    if (result.sampledPixels == 0) {
        return result;
    }
    result.minimumLuma = minimum;
    result.maximumLuma = maximum;
    result.meanLuma = sum / static_cast<double>(result.sampledPixels);
    const auto percentile = [&result](double fraction) {
        const auto rank = static_cast<std::uint64_t>(std::ceil(
            fraction * static_cast<double>(result.sampledPixels)));
        std::uint64_t cumulative = 0;
        for (std::size_t bin = 0; bin < result.histogram.size(); ++bin) {
            cumulative += result.histogram[bin];
            if (cumulative >= std::max<std::uint64_t>(1, rank)) {
                return static_cast<double>(bin);
            }
        }
        return 255.0;
    };
    result.percentile01 = percentile(0.01);
    result.percentile50 = percentile(0.50);
    result.percentile95 = percentile(0.95);
    result.percentile99 = percentile(0.99);
    result.saturatedFraction /= static_cast<double>(result.sampledPixels);
    result.sharpness = gradientSamples == 0
                           ? 0.0
                           : gradientSum / static_cast<double>(gradientSamples);
    result.featureScore = strongestFeature / (255.0 * 255.0);
    result.featureDetected = result.featureScore >= 0.005;
    const double variance = std::max(
        0.0, sumSquares / static_cast<double>(result.sampledPixels) -
                 result.meanLuma * result.meanLuma);
    result.contrast = std::sqrt(variance) / 255.0;
    // Use the observed dynamic range rather than mean + sigma. The latter changes
    // drastically when a solar/lunar disc fills more of a cropped ROI and therefore
    // underestimates the diameter after ROI changes.
    // A planet may occupy less than one percent of a large ROI.  P99 can then
    // still describe textured sky/background and make that background part of
    // the detected outline.  P99.9 remains robust against isolated hot pixels
    // while retaining compact planetary discs down to roughly 0.1% of the ROI.
    const double percentile999 = percentile(0.999);
    const double robustHighlight = percentile999 > result.percentile01 + 4.0
        ? percentile999 : result.maximumLuma;
    const double threshold = std::clamp(
        result.percentile01 + objectThresholdFraction *
            std::max(1.0, robustHighlight - result.percentile01),
        1.0, 254.0);
    result.objectDetectionThreshold = threshold;

    // Segment connected threshold regions before fitting the outline.  The old
    // intensity-weighted centroid moved towards bright plage and the diameter
    // was biased by dark filaments.  Selecting one connected body and fitting
    // its boundary makes solar/lunar geometry independent of surface texture.
    const auto gridWidth = static_cast<std::uint32_t>(
        (region.width + sampleStride - 1U) / sampleStride);
    const auto gridHeight = static_cast<std::uint32_t>(
        (region.height + sampleStride - 1U) / sampleStride);
    const auto gridIndex = [gridWidth](std::uint32_t x, std::uint32_t y) {
        return static_cast<std::size_t>(y) * gridWidth + x;
    };
    std::vector<std::uint8_t> objectMask(
        static_cast<std::size_t>(gridWidth) * gridHeight, 0U);
    for (std::uint32_t gy = 0; gy < gridHeight; ++gy) {
        const auto y = std::min(region.y + gy * sampleStride,
                                region.y + region.height - 1U);
        for (std::uint32_t gx = 0; gx < gridWidth; ++gx) {
            const auto x = std::min(region.x + gx * sampleStride,
                                    region.x + region.width - 1U);
            objectMask[gridIndex(gx, gy)] = readPixel(frame, x, y).luma > threshold;
        }
    }

    std::vector<std::uint8_t> visited(objectMask.size(), 0U);
    std::vector<std::size_t> largestComponent;
    for (std::uint32_t seedY = 0; seedY < gridHeight; ++seedY) {
        for (std::uint32_t seedX = 0; seedX < gridWidth; ++seedX) {
            const auto seed = gridIndex(seedX, seedY);
            if (!objectMask[seed] || visited[seed]) continue;
            std::deque<std::pair<std::uint32_t, std::uint32_t>> queue;
            std::vector<std::size_t> component;
            queue.emplace_back(seedX, seedY);
            visited[seed] = 1U;
            while (!queue.empty()) {
                const auto [x, y] = queue.front();
                queue.pop_front();
                component.push_back(gridIndex(x, y));
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0) continue;
                        const int nx = static_cast<int>(x) + dx;
                        const int ny = static_cast<int>(y) + dy;
                        if (nx < 0 || ny < 0 || nx >= static_cast<int>(gridWidth) ||
                            ny >= static_cast<int>(gridHeight)) continue;
                        const auto next = gridIndex(static_cast<std::uint32_t>(nx),
                                                    static_cast<std::uint32_t>(ny));
                        if (objectMask[next] && !visited[next]) {
                            visited[next] = 1U;
                            queue.emplace_back(static_cast<std::uint32_t>(nx),
                                               static_cast<std::uint32_t>(ny));
                        }
                    }
                }
            }
            if (component.size() > largestComponent.size()) {
                largestComponent = std::move(component);
            }
        }
    }

    if (largestComponent.size() >= 4) {
        std::vector<std::uint8_t> selected(objectMask.size(), 0U);
        for (const auto index : largestComponent) selected[index] = 1U;
        std::vector<std::pair<double, double>> boundary;
        std::vector<std::pair<double, double>> freeLimbBoundary;
        boundary.reserve(largestComponent.size());
        freeLimbBoundary.reserve(largestComponent.size());
        bool clipped = false;
        for (const auto index : largestComponent) {
            const auto gx = static_cast<std::uint32_t>(index % gridWidth);
            const auto gy = static_cast<std::uint32_t>(index / gridWidth);
            const auto x = std::min(region.x + gx * sampleStride,
                                    region.x + region.width - 1U);
            const auto y = std::min(region.y + gy * sampleStride,
                                    region.y + region.height - 1U);
            const bool frameEdge = gx == 0 || gy == 0 || gx + 1U == gridWidth ||
                                   gy + 1U == gridHeight;
            clipped = clipped || frameEdge;
            bool edge = frameEdge;
            for (int dy = -1; dy <= 1 && !edge; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const int nx = static_cast<int>(gx) + dx;
                    const int ny = static_cast<int>(gy) + dy;
                    if (nx < 0 || ny < 0 || nx >= static_cast<int>(gridWidth) ||
                        ny >= static_cast<int>(gridHeight) ||
                        !selected[gridIndex(static_cast<std::uint32_t>(nx),
                                            static_cast<std::uint32_t>(ny))]) {
                        edge = true;
                        break;
                    }
                }
            }
            if (edge) {
                boundary.emplace_back(x, y);
                // The ROI border is an artificial chord. Exclude it before
                // finding the convex outer limb so clipped discs and lunar
                // crescents retain their parent circle.
                if (!frameEdge) freeLimbBoundary.emplace_back(x, y);
            }
        }

        auto limbHull = convexHull(freeLimbBoundary.size() >= 6
                                       ? freeLimbBoundary : boundary);
        const double imageExtent = static_cast<double>(
            std::max(region.width, region.height));
        FittedCircle circle = clipped ? FittedCircle{} : fitCircle(boundary);
        auto fitQuality = circleFitQuality(circle, boundary, imageExtent);
        if (!fitQuality.reliable) {
            circle = fitCircle(limbHull);
            // A high-resolution close-up can contain only a short natural
            // lunar-limb arc while the parent circle centre lies outside the
            // ROI.  Sixteen percent of a full circumference was too strict
            // for that common case and prevented every body-fixed overlay
            // from being drawn.  Keep the strict requirement for complete
            // discs, but accept a well fitted 20-degree free limb when the
            // connected body is demonstrably clipped by the frame.
            fitQuality = circleFitQuality(
                circle, limbHull, imageExtent, clipped ? 0.055 : 0.16);
        }
        if (!circle.valid) {
            double geometricX = 0.0;
            double geometricY = 0.0;
            for (const auto index : largestComponent) {
                geometricX += region.x + (index % gridWidth) * sampleStride;
                geometricY += region.y + (index / gridWidth) * sampleStride;
            }
            geometricX /= static_cast<double>(largestComponent.size());
            geometricY /= static_cast<double>(largestComponent.size());
            const double estimatedArea = static_cast<double>(largestComponent.size()) *
                                         sampleStride * sampleStride;
            circle = {geometricX, geometricY,
                      std::sqrt(estimatedArea / std::numbers::pi), true};
        }

        // Refine on the full-resolution limb gradient.  Robust residual
        // rejection suppresses prominences, mountains and isolated cloud gaps.
        if (!clipped && circle.radius >= 4.0) {
            std::vector<std::pair<double, double>> limbPoints;
            const double radialStep = std::max(0.75, circle.radius / 500.0);
            const double gradientOffset = std::max(1.0, circle.radius / 300.0);
            for (int angleIndex = 0; angleIndex < 240; ++angleIndex) {
                const double angle = 2.0 * std::numbers::pi * angleIndex / 240.0;
                const double cosine = std::cos(angle);
                const double sine = std::sin(angle);
                double bestRadius = 0.0;
                double bestGradient = 0.0;
                for (double radius = circle.radius * 0.82;
                     radius <= circle.radius * 1.18; radius += radialStep) {
                    const auto sample = [&](double offset) {
                        const int x = static_cast<int>(std::lround(
                            circle.x + cosine * (radius + offset)));
                        const int y = static_cast<int>(std::lround(
                            circle.y + sine * (radius + offset)));
                        if (x < static_cast<int>(region.x) ||
                            y < static_cast<int>(region.y) ||
                            x >= static_cast<int>(region.x + region.width) ||
                            y >= static_cast<int>(region.y + region.height)) {
                            return 0.0;
                        }
                        return readPixel(frame, static_cast<std::uint32_t>(x),
                                         static_cast<std::uint32_t>(y)).luma;
                    };
                    const double inside = 0.5 * (sample(-gradientOffset) +
                                                 sample(-2.0 * gradientOffset));
                    const double outside = 0.5 * (sample(gradientOffset) +
                                                  sample(2.0 * gradientOffset));
                    const double gradient = inside - outside;
                    if (gradient > bestGradient) {
                        bestGradient = gradient;
                        bestRadius = radius;
                    }
                }
                if (bestRadius > 0.0 && bestGradient >=
                        std::max(3.0, (robustHighlight - result.percentile01) * 0.04)) {
                    limbPoints.emplace_back(circle.x + cosine * bestRadius,
                                            circle.y + sine * bestRadius);
                }
            }
            if (limbPoints.size() >= 48) {
                auto refined = fitCircle(limbPoints);
                if (refined.valid && refined.radius > circle.radius * 0.75 &&
                    refined.radius < circle.radius * 1.25) {
                    std::vector<double> residuals;
                    residuals.reserve(limbPoints.size());
                    for (const auto& [x, y] : limbPoints) {
                        residuals.push_back(std::abs(
                            std::hypot(x - refined.x, y - refined.y) - refined.radius));
                    }
                    const double residualMedian = median(residuals);
                    std::vector<double> deviations;
                    deviations.reserve(residuals.size());
                    for (const double residual : residuals) {
                        deviations.push_back(std::abs(residual - residualMedian));
                    }
                    const double limit = residualMedian +
                        std::max(1.5, 3.5 * median(std::move(deviations)));
                    std::vector<std::pair<double, double>> inliers;
                    for (std::size_t i = 0; i < limbPoints.size(); ++i) {
                        if (residuals[i] <= limit) inliers.push_back(limbPoints[i]);
                    }
                    if (const auto robust = fitCircle(inliers); robust.valid) {
                        circle = robust;
                    } else {
                        circle = refined;
                    }
                    fitQuality = circleFitQuality(
                        circle, limbPoints,
                        static_cast<double>(std::max(region.width, region.height)));
                }
            }
        }

        result.objectDetected = circle.valid;
        result.centroidX = circle.x;
        result.centroidY = circle.y;
        result.equivalentDiameter = circle.radius * 2.0;
        result.objectClipped = clipped;
        result.outlineFitReliable = fitQuality.reliable;
        result.outlineAngularCoverage = fitQuality.angularCoverage;
        result.outlineFitRmsPixels = fitQuality.rmsPixels;
    }

    const bool color = frame.descriptor.pixelFormat == PixelFormat::Rgb24 ||
                       frame.descriptor.pixelFormat == PixelFormat::Bgr24;
    if (color && redWeight > 0.0 && greenWeight > 0.0 && blueWeight > 0.0) {
        const double gx = greenX / greenWeight;
        const double gy = greenY / greenWeight;
        result.redMinusGreen = {
            redX / redWeight - gx, redY / redWeight - gy, true};
        result.blueMinusGreen = {
            blueX / blueWeight - gx, blueY / blueWeight - gy, true};
    }

    const double focusComponent = result.sharpness / (result.sharpness + 0.01);
    const double exposurePenalty = std::clamp(result.saturatedFraction * 10.0, 0.0, 0.9);
    result.qualityScore = 100.0 * focusComponent * (1.0 - exposurePenalty);
    return result;
}

} // namespace planetcapture
