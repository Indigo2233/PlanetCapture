#include "planetcapture/core/scientific_tools.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <stdexcept>

namespace planetcapture {
namespace {

constexpr double kArcsecondsPerRadian = 206'264.80624709636;

double lumaAt(const Frame& frame, std::uint32_t x, std::uint32_t y)
{
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(frame.data->data());
    const auto row = static_cast<std::size_t>(y) * frame.descriptor.strideBytes;
    switch (frame.descriptor.pixelFormat) {
    case PixelFormat::Mono8:
    case PixelFormat::Raw8:
        return bytes[row + x];
    case PixelFormat::Mono16:
    case PixelFormat::Raw16: {
        const auto offset = row + static_cast<std::size_t>(x) * 2U;
        const auto value = static_cast<std::uint16_t>(bytes[offset]) |
                           (static_cast<std::uint16_t>(bytes[offset + 1U]) << 8U);
        return static_cast<double>(value) / 257.0;
    }
    case PixelFormat::Rgb24:
    case PixelFormat::Bgr24: {
        const auto offset = row + static_cast<std::size_t>(x) * 3U;
        const bool bgr = frame.descriptor.pixelFormat == PixelFormat::Bgr24;
        const double red = bytes[offset + (bgr ? 2U : 0U)];
        const double green = bytes[offset + 1U];
        const double blue = bytes[offset + (bgr ? 0U : 2U)];
        return 0.2126 * red + 0.7152 * green + 0.0722 * blue;
    }
    }
    return 0.0;
}

void validateFrame(const Frame& frame)
{
    if (!frame.data || frame.descriptor.width == 0 || frame.descriptor.height == 0) {
        throw std::invalid_argument("Scientific analysis requires a non-empty frame");
    }
    const auto bytes = static_cast<std::uint64_t>(frame.descriptor.strideBytes) *
                       frame.descriptor.height;
    if (frame.descriptor.strideBytes <
            frame.descriptor.width * bytesPerPixel(frame.descriptor.pixelFormat) ||
        frame.data->size() < bytes) {
        throw std::invalid_argument("Scientific analysis frame buffer is too small");
    }
}

double wavelengthAt(const SpectrumExtractionSettings& settings, double pixel)
{
    const double span = settings.calibrationPixel1 - settings.calibrationPixel0;
    if (std::abs(span) < 1.0e-9) return pixel;
    return settings.calibrationWavelength0Nanometers +
        (pixel - settings.calibrationPixel0) *
        (settings.calibrationWavelength1Nanometers -
         settings.calibrationWavelength0Nanometers) / span;
}

std::vector<SpectrumPeak> findSpectrumPeaks(
    const SpectrumProfile& profile,
    double sigmaThreshold,
    std::uint32_t maximumPeaks)
{
    if (profile.intensity.size() < 3 || maximumPeaks == 0) return {};
    const double mean = std::accumulate(
        profile.intensity.begin(), profile.intensity.end(), 0.0) /
        static_cast<double>(profile.intensity.size());
    double squareSum = 0.0;
    for (const double value : profile.intensity) {
        const double delta = value - mean;
        squareSum += delta * delta;
    }
    const double sigma = std::sqrt(squareSum /
                                   static_cast<double>(profile.intensity.size()));
    const double threshold = mean + sigmaThreshold * sigma;
    std::vector<SpectrumPeak> candidates;
    for (std::size_t index = 1; index + 1 < profile.intensity.size(); ++index) {
        const double value = profile.intensity[index];
        if (value < threshold || value < profile.intensity[index - 1] ||
            value <= profile.intensity[index + 1]) {
            continue;
        }
        candidates.push_back({
            static_cast<std::uint32_t>(index),
            profile.wavelengthsNanometers[index], value,
            sigma > 1.0e-9 ? (value - mean) / sigma : 0.0});
    }
    std::ranges::sort(candidates, {}, &SpectrumPeak::intensity);
    std::reverse(candidates.begin(), candidates.end());
    std::vector<SpectrumPeak> selected;
    for (const auto& candidate : candidates) {
        const bool separated = std::ranges::all_of(selected, [&](const auto& existing) {
            return std::abs(static_cast<int>(candidate.pixel) -
                            static_cast<int>(existing.pixel)) >= 5;
        });
        if (separated) selected.push_back(candidate);
        if (selected.size() >= maximumPeaks) break;
    }
    std::ranges::sort(selected, {}, &SpectrumPeak::pixel);
    return selected;
}

double dryAirRefractivityPpm(double wavelengthNanometers)
{
    const double wavelengthMicrometers = wavelengthNanometers * 1.0e-3;
    const double sigmaSquared = 1.0 / (wavelengthMicrometers * wavelengthMicrometers);
    return 64.328 + 29'498.1 / (146.0 - sigmaSquared) +
           255.4 / (41.0 - sigmaSquared);
}

} // namespace

SpectrumProfile extractSpectrum(
    const Frame& frame, const SpectrumExtractionSettings& settings)
{
    validateFrame(frame);
    if (settings.apertureWidth == 0 || settings.maximumPeaks > 100 ||
        !std::isfinite(settings.peakSigma) || settings.peakSigma < 0.0 ||
        !std::isfinite(settings.calibrationPixel0) ||
        !std::isfinite(settings.calibrationPixel1) ||
        !std::isfinite(settings.calibrationWavelength0Nanometers) ||
        !std::isfinite(settings.calibrationWavelength1Nanometers)) {
        throw std::invalid_argument("Invalid spectrum extraction settings");
    }

    const std::uint32_t dispersionLength = settings.axis == SpectrumAxis::Horizontal
        ? frame.descriptor.width : frame.descriptor.height;
    const std::uint32_t crossLength = settings.axis == SpectrumAxis::Horizontal
        ? frame.descriptor.height : frame.descriptor.width;
    const std::uint32_t center = settings.traceCenter == 0
        ? crossLength / 2U : std::min(settings.traceCenter, crossLength - 1U);
    const std::uint32_t half = settings.apertureWidth / 2U;
    const std::uint32_t apertureBegin = center > half ? center - half : 0U;
    const std::uint32_t apertureEnd = std::min(
        crossLength, apertureBegin + settings.apertureWidth);

    SpectrumProfile result;
    result.sequence = frame.descriptor.sequence;
    result.axis = settings.axis;
    result.intensity.resize(dispersionLength);
    result.background.resize(dispersionLength);
    result.wavelengthsNanometers.resize(dispersionLength);

    for (std::uint32_t dispersion = 0; dispersion < dispersionLength; ++dispersion) {
        double apertureSum = 0.0;
        std::uint32_t apertureCount = 0;
        for (std::uint32_t cross = apertureBegin; cross < apertureEnd; ++cross) {
            const auto x = settings.axis == SpectrumAxis::Horizontal ? dispersion : cross;
            const auto y = settings.axis == SpectrumAxis::Horizontal ? cross : dispersion;
            apertureSum += lumaAt(frame, x, y);
            ++apertureCount;
        }

        double backgroundSum = 0.0;
        std::uint32_t backgroundCount = 0;
        const auto sampleBackground = [&](std::uint32_t begin, std::uint32_t end) {
            for (std::uint32_t cross = begin; cross < end; ++cross) {
                const auto x = settings.axis == SpectrumAxis::Horizontal ? dispersion : cross;
                const auto y = settings.axis == SpectrumAxis::Horizontal ? cross : dispersion;
                backgroundSum += lumaAt(frame, x, y);
                ++backgroundCount;
            }
        };
        const std::uint32_t lowerEnd = apertureBegin > settings.backgroundGap
            ? apertureBegin - settings.backgroundGap : 0U;
        const std::uint32_t lowerBegin = lowerEnd > settings.backgroundWidth
            ? lowerEnd - settings.backgroundWidth : 0U;
        sampleBackground(lowerBegin, lowerEnd);
        const std::uint32_t upperBegin = std::min(
            crossLength, apertureEnd + settings.backgroundGap);
        const std::uint32_t upperEnd = std::min(
            crossLength, upperBegin + settings.backgroundWidth);
        sampleBackground(upperBegin, upperEnd);

        const double apertureMean = apertureCount == 0 ? 0.0 :
            apertureSum / static_cast<double>(apertureCount);
        const double backgroundMean = backgroundCount == 0 ? 0.0 :
            backgroundSum / static_cast<double>(backgroundCount);
        result.background[dispersion] = backgroundMean;
        result.intensity[dispersion] = apertureMean -
            (settings.subtractBackground ? backgroundMean : 0.0);
        result.wavelengthsNanometers[dispersion] = wavelengthAt(settings, dispersion);
    }

    if (settings.smoothingRadius > 0 && !result.intensity.empty()) {
        auto source = result.intensity;
        for (std::size_t index = 0; index < source.size(); ++index) {
            const auto begin = index > settings.smoothingRadius
                ? index - settings.smoothingRadius : 0U;
            const auto end = std::min(
                source.size(), index + static_cast<std::size_t>(settings.smoothingRadius) + 1U);
            result.intensity[index] = std::accumulate(
                source.begin() + static_cast<std::ptrdiff_t>(begin),
                source.begin() + static_cast<std::ptrdiff_t>(end), 0.0) /
                static_cast<double>(end - begin);
        }
    }
    const auto [minimum, maximum] = std::minmax_element(
        result.intensity.begin(), result.intensity.end());
    result.minimum = minimum == result.intensity.end() ? 0.0 : *minimum;
    result.maximum = maximum == result.intensity.end() ? 0.0 : *maximum;
    for (const double value : result.intensity) {
        result.integratedFlux += std::max(0.0, value);
    }
    result.peaks = findSpectrumPeaks(result, settings.peakSigma, settings.maximumPeaks);
    return result;
}

void SpectrumAccumulator::reset() noexcept
{
    count_ = 0;
    average_ = {};
}

SpectrumProfile SpectrumAccumulator::add(const SpectrumProfile& profile)
{
    if (profile.intensity.empty()) return average_;
    if (count_ == 0 || average_.intensity.size() != profile.intensity.size() ||
        average_.axis != profile.axis) {
        average_ = profile;
        average_.peaks.clear();
        count_ = 1;
        return average_;
    }
    ++count_;
    const double weight = 1.0 / static_cast<double>(count_);
    for (std::size_t index = 0; index < profile.intensity.size(); ++index) {
        average_.intensity[index] +=
            (profile.intensity[index] - average_.intensity[index]) * weight;
        average_.background[index] +=
            (profile.background[index] - average_.background[index]) * weight;
    }
    average_.sequence = profile.sequence;
    average_.wavelengthsNanometers = profile.wavelengthsNanometers;
    average_.peaks = profile.peaks;
    const auto [minimum, maximum] = std::minmax_element(
        average_.intensity.begin(), average_.intensity.end());
    average_.minimum = *minimum;
    average_.maximum = *maximum;
    average_.integratedFlux = std::accumulate(
        average_.intensity.begin(), average_.intensity.end(), 0.0,
        [](double total, double value) { return total + std::max(0.0, value); });
    return average_;
}

std::vector<DetectedPointSource> detectPointSources(
    const Frame& frame, const PointSourceSettings& settings)
{
    validateFrame(frame);
    if (!std::isfinite(settings.thresholdSigma) || settings.thresholdSigma <= 0.0 ||
        settings.maximumSources > 1'000 ||
        !std::isfinite(settings.minimumSeparationPixels) ||
        settings.minimumSeparationPixels < 1.0) {
        throw std::invalid_argument("Invalid point source detection settings");
    }
    const auto pixels = static_cast<std::uint64_t>(frame.descriptor.width) *
                        frame.descriptor.height;
    const auto stride = static_cast<std::uint32_t>(std::max(
        1.0, std::ceil(std::sqrt(static_cast<double>(pixels) / 250'000.0))));
    double sum = 0.0, squareSum = 0.0;
    std::uint64_t count = 0;
    for (std::uint32_t y = 0; y < frame.descriptor.height; y += stride) {
        for (std::uint32_t x = 0; x < frame.descriptor.width; x += stride) {
            const double value = lumaAt(frame, x, y);
            sum += value;
            squareSum += value * value;
            ++count;
        }
    }
    if (count == 0) return {};
    const double mean = sum / static_cast<double>(count);
    const double sigma = std::sqrt(std::max(
        0.0, squareSum / static_cast<double>(count) - mean * mean));
    const double threshold = mean + settings.thresholdSigma * sigma;

    std::vector<DetectedPointSource> candidates;
    for (std::uint32_t y = stride; y + stride < frame.descriptor.height; y += stride) {
        for (std::uint32_t x = stride; x + stride < frame.descriptor.width; x += stride) {
            const double peak = lumaAt(frame, x, y);
            if (peak < threshold) continue;
            bool localMaximum = true;
            for (int dy = -1; dy <= 1 && localMaximum; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const auto sampleX = static_cast<std::uint32_t>(
                        static_cast<int>(x) + dx * static_cast<int>(stride));
                    const auto sampleY = static_cast<std::uint32_t>(
                        static_cast<int>(y) + dy * static_cast<int>(stride));
                    if (lumaAt(frame, sampleX, sampleY) > peak) {
                        localMaximum = false;
                        break;
                    }
                }
            }
            if (!localMaximum) continue;

            double weightSum = 0.0, weightedX = 0.0, weightedY = 0.0;
            double radiusSquareSum = 0.0;
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    const int sampleX = static_cast<int>(x) + dx * static_cast<int>(stride);
                    const int sampleY = static_cast<int>(y) + dy * static_cast<int>(stride);
                    if (sampleX < 0 || sampleY < 0 ||
                        sampleX >= static_cast<int>(frame.descriptor.width) ||
                        sampleY >= static_cast<int>(frame.descriptor.height)) continue;
                    const double weight = std::max(
                        0.0, lumaAt(frame, sampleX, sampleY) - mean);
                    weightSum += weight;
                    weightedX += weight * sampleX;
                    weightedY += weight * sampleY;
                    radiusSquareSum += weight *
                        (dx * dx + dy * dy) * stride * stride;
                }
            }
            if (weightSum <= 0.0) continue;
            candidates.push_back({
                weightedX / weightSum,
                weightedY / weightSum,
                peak,
                weightSum,
                2.355 * std::sqrt(radiusSquareSum / (2.0 * weightSum)),
                sigma > 1.0e-9 ? (peak - mean) / sigma : 0.0});
        }
    }
    std::ranges::sort(candidates, {}, &DetectedPointSource::integratedBrightness);
    std::reverse(candidates.begin(), candidates.end());
    std::vector<DetectedPointSource> result;
    for (const auto& candidate : candidates) {
        const bool separated = std::ranges::all_of(result, [&](const auto& existing) {
            return std::hypot(candidate.x - existing.x, candidate.y - existing.y) >=
                   settings.minimumSeparationPixels;
        });
        if (separated) result.push_back(candidate);
        if (result.size() >= settings.maximumSources) break;
    }
    return result;
}

ObjectGeometryCalculation calculateObjectGeometry(
    double diameterPixels, double angularDiameterArcseconds,
    double pixelSizeMicrometers, double apertureMillimeters,
    std::uint32_t frameWidth, std::uint32_t frameHeight)
{
    if (!std::isfinite(diameterPixels) || diameterPixels <= 0.0 ||
        !std::isfinite(angularDiameterArcseconds) || angularDiameterArcseconds <= 0.0 ||
        !std::isfinite(pixelSizeMicrometers) || pixelSizeMicrometers <= 0.0 ||
        !std::isfinite(apertureMillimeters) || apertureMillimeters <= 0.0 ||
        frameWidth == 0 || frameHeight == 0) {
        throw std::invalid_argument("Object geometry inputs must be finite and positive");
    }
    const double imageScale = angularDiameterArcseconds / diameterPixels;
    const double focalLength = 206.26480624709636 * pixelSizeMicrometers / imageScale;
    return {
        diameterPixels,
        angularDiameterArcseconds,
        imageScale,
        focalLength,
        focalLength / apertureMillimeters,
        imageScale * frameWidth / 60.0,
        imageScale * frameHeight / 60.0,
        100.0 / diameterPixels,
    };
}

IntensityProfile extractIntensityProfile(
    const Frame& frame, const IntensityProfileSettings& settings)
{
    validateFrame(frame);
    if (settings.stripWidth == 0 || settings.stripWidth > 10'000 ||
        settings.smoothingRadius > 10'000) {
        throw std::invalid_argument("Invalid intensity profile settings");
    }
    const auto profileLength = settings.axis == SpectrumAxis::Horizontal
        ? frame.descriptor.width : frame.descriptor.height;
    const auto crossLength = settings.axis == SpectrumAxis::Horizontal
        ? frame.descriptor.height : frame.descriptor.width;
    const auto center = settings.center == 0
        ? crossLength / 2U : std::min(settings.center, crossLength - 1U);
    const auto half = settings.stripWidth / 2U;
    const auto begin = center > half ? center - half : 0U;
    const auto end = std::min(crossLength, begin + settings.stripWidth);

    IntensityProfile result;
    result.sequence = frame.descriptor.sequence;
    result.axis = settings.axis;
    result.positionsPixels.resize(profileLength);
    result.intensity.resize(profileLength);
    for (std::uint32_t position = 0; position < profileLength; ++position) {
        double sum = 0.0;
        std::uint32_t count = 0;
        for (std::uint32_t cross = begin; cross < end; ++cross) {
            const auto x = settings.axis == SpectrumAxis::Horizontal
                ? position : cross;
            const auto y = settings.axis == SpectrumAxis::Horizontal
                ? cross : position;
            sum += lumaAt(frame, x, y);
            ++count;
        }
        result.positionsPixels[position] = position;
        result.intensity[position] = count == 0 ? 0.0 : sum / count;
    }
    if (settings.smoothingRadius > 0) {
        const auto source = result.intensity;
        for (std::size_t index = 0; index < source.size(); ++index) {
            const auto start = index > settings.smoothingRadius
                ? index - settings.smoothingRadius : 0U;
            const auto stop = std::min(
                source.size(), index +
                    static_cast<std::size_t>(settings.smoothingRadius) + 1U);
            result.intensity[index] = std::accumulate(
                source.begin() + static_cast<std::ptrdiff_t>(start),
                source.begin() + static_cast<std::ptrdiff_t>(stop), 0.0) /
                static_cast<double>(stop - start);
        }
    }
    const auto [minimum, maximum] = std::minmax_element(
        result.intensity.begin(), result.intensity.end());
    result.minimum = minimum == result.intensity.end() ? 0.0 : *minimum;
    result.maximum = maximum == result.intensity.end() ? 0.0 : *maximum;
    result.mean = result.intensity.empty() ? 0.0 : std::accumulate(
        result.intensity.begin(), result.intensity.end(), 0.0) /
        static_cast<double>(result.intensity.size());
    if (maximum != result.intensity.end()) {
        result.peakPositionPixels = static_cast<double>(
            std::distance(result.intensity.begin(), maximum));
    }
    return result;
}

SensorCharacterization calculateSensorCharacterization(
    double biasMeanAdu, double biasDifferenceVarianceAduSquared,
    double flatMeanAdu, double flatDifferenceVarianceAduSquared,
    double saturationAdu, std::uint32_t bitDepth)
{
    if (!std::isfinite(biasMeanAdu) || biasMeanAdu < 0.0 ||
        !std::isfinite(biasDifferenceVarianceAduSquared) ||
        biasDifferenceVarianceAduSquared < 0.0 ||
        !std::isfinite(flatMeanAdu) || flatMeanAdu <= biasMeanAdu ||
        !std::isfinite(flatDifferenceVarianceAduSquared) ||
        flatDifferenceVarianceAduSquared <= biasDifferenceVarianceAduSquared ||
        !std::isfinite(saturationAdu) || saturationAdu <= biasMeanAdu ||
        bitDepth == 0 || bitDepth > 24) {
        throw std::invalid_argument("Invalid photon-transfer sensor inputs");
    }
    const double signalAdu = flatMeanAdu - biasMeanAdu;
    const double shotDifferenceVariance =
        flatDifferenceVarianceAduSquared - biasDifferenceVarianceAduSquared;
    const double gain = 2.0 * signalAdu / shotDifferenceVariance;
    const double readNoise = gain *
        std::sqrt(biasDifferenceVarianceAduSquared / 2.0);
    const double fullWell = gain * (saturationAdu - biasMeanAdu);
    const double dynamicRange = readNoise > 0.0
        ? std::log2(fullWell / readNoise)
        : static_cast<double>(bitDepth);
    const double digitalLevels = std::ldexp(1.0, static_cast<int>(bitDepth));
    return {
        gain,
        readNoise,
        fullWell,
        std::max(0.0, dynamicRange),
        std::min(digitalLevels, fullWell / std::max(gain, 1.0e-12)),
    };
}

AtmosphericDispersionCalculation calculateAtmosphericDispersion(
    double altitudeDegrees, double pressureHectopascals,
    double temperatureCelsius, double relativeHumidityPercent,
    double blueWavelengthNanometers, double redWavelengthNanometers,
    double imageScaleArcsecondsPerPixel)
{
    if (!std::isfinite(altitudeDegrees) || altitudeDegrees <= 0.0 ||
        altitudeDegrees > 90.0 || !std::isfinite(pressureHectopascals) ||
        pressureHectopascals <= 0.0 || !std::isfinite(temperatureCelsius) ||
        temperatureCelsius <= -273.15 || !std::isfinite(relativeHumidityPercent) ||
        relativeHumidityPercent < 0.0 || relativeHumidityPercent > 100.0 ||
        !std::isfinite(blueWavelengthNanometers) || blueWavelengthNanometers < 300.0 ||
        !std::isfinite(redWavelengthNanometers) || redWavelengthNanometers > 1'100.0 ||
        blueWavelengthNanometers >= redWavelengthNanometers ||
        !std::isfinite(imageScaleArcsecondsPerPixel) ||
        imageScaleArcsecondsPerPixel <= 0.0) {
        throw std::invalid_argument("Invalid atmospheric dispersion inputs");
    }
    const double densityScale = pressureHectopascals / 1'013.25 *
        288.15 / (273.15 + temperatureCelsius);
    const double humidityScale = 1.0 - 0.0006 * relativeHumidityPercent;
    const double blue = dryAirRefractivityPpm(blueWavelengthNanometers) *
                        densityScale * humidityScale;
    const double red = dryAirRefractivityPpm(redWavelengthNanometers) *
                       densityScale * humidityScale;
    const double zenithDistance = 90.0 - altitudeDegrees;
    const double differential = std::abs(blue - red) * 1.0e-6 *
        std::tan(zenithDistance * std::numbers::pi / 180.0) * kArcsecondsPerRadian;
    return {
        altitudeDegrees,
        zenithDistance,
        blue,
        red,
        differential,
        differential / imageScaleArcsecondsPerPixel,
    };
}

void BrightTransientDetector::reset() noexcept
{
    frameWidth_ = 0;
    frameHeight_ = 0;
    stepX_ = 0;
    stepY_ = 0;
    gridWidth_ = 0;
    gridHeight_ = 0;
    baselineSamples_ = 0;
    baselineTarget_ = 0;
    cooldownRemaining_ = 0;
    eventCount_ = 0;
    mean_.clear();
    varianceOrM2_.clear();
}

BrightTransientResult BrightTransientDetector::update(
    const Frame& frame, const BrightTransientSettings& settings)
{
    validateFrame(frame);
    if (settings.baselineFrames < 3 || settings.baselineFrames > 10'000 ||
        !std::isfinite(settings.thresholdSigma) || settings.thresholdSigma < 2.0 ||
        settings.thresholdSigma > 100.0 ||
        !std::isfinite(settings.minimumDeltaAdu) || settings.minimumDeltaAdu < 1.0 ||
        settings.minimumDeltaAdu > 255.0 ||
        !std::isfinite(settings.minimumNoiseAdu) || settings.minimumNoiseAdu <= 0.0 ||
        settings.minimumClusterSamples == 0 || settings.minimumClusterSamples > 9 ||
        settings.maximumActiveSamples < settings.minimumClusterSamples ||
        !std::isfinite(settings.maximumNegativeToPositiveRatio) ||
        settings.maximumNegativeToPositiveRatio < 0.0 ||
        settings.maximumNegativeToPositiveRatio > 10.0 ||
        settings.maximumGridWidth < 8 || settings.maximumGridHeight < 8) {
        throw std::invalid_argument("Invalid bright transient detection settings");
    }

    const auto requestedStepX = std::max<std::uint32_t>(
        1, (frame.descriptor.width + settings.maximumGridWidth - 1) /
               settings.maximumGridWidth);
    const auto requestedStepY = std::max<std::uint32_t>(
        1, (frame.descriptor.height + settings.maximumGridHeight - 1) /
               settings.maximumGridHeight);
    const bool geometryChanged = frameWidth_ != frame.descriptor.width ||
        frameHeight_ != frame.descriptor.height || stepX_ != requestedStepX ||
        stepY_ != requestedStepY || baselineTarget_ != settings.baselineFrames;
    if (geometryChanged) {
        reset();
        frameWidth_ = frame.descriptor.width;
        frameHeight_ = frame.descriptor.height;
        stepX_ = requestedStepX;
        stepY_ = requestedStepY;
        gridWidth_ = (frameWidth_ + stepX_ - 1) / stepX_;
        gridHeight_ = (frameHeight_ + stepY_ - 1) / stepY_;
        baselineTarget_ = settings.baselineFrames;
        mean_.assign(static_cast<std::size_t>(gridWidth_) * gridHeight_, 0.0);
        varianceOrM2_.assign(mean_.size(), 0.0);
    }

    BrightTransientResult result;
    result.sequence = frame.descriptor.sequence;
    result.eventCount = eventCount_;
    std::vector<double> current(mean_.size());
    for (std::uint32_t gridY = 0; gridY < gridHeight_; ++gridY) {
        const auto y = std::min(frameHeight_ - 1, gridY * stepY_ + stepY_ / 2);
        for (std::uint32_t gridX = 0; gridX < gridWidth_; ++gridX) {
            const auto x = std::min(frameWidth_ - 1, gridX * stepX_ + stepX_ / 2);
            current[static_cast<std::size_t>(gridY) * gridWidth_ + gridX] =
                lumaAt(frame, x, y);
        }
    }

    if (baselineSamples_ < baselineTarget_) {
        ++baselineSamples_;
        const double count = static_cast<double>(baselineSamples_);
        for (std::size_t index = 0; index < current.size(); ++index) {
            const double delta = current[index] - mean_[index];
            mean_[index] += delta / count;
            const double deltaAfter = current[index] - mean_[index];
            varianceOrM2_[index] += delta * deltaAfter;
        }
        if (baselineSamples_ == baselineTarget_) {
            const double divisor = static_cast<double>(baselineSamples_ - 1);
            for (auto& value : varianceOrM2_) value /= divisor;
        }
        result.baselineSamples = baselineSamples_;
        result.baselineReady = baselineSamples_ >= baselineTarget_;
        return result;
    }

    result.baselineReady = true;
    result.baselineSamples = baselineSamples_;
    std::vector<double> residual(current.size());
    for (std::size_t index = 0; index < current.size(); ++index) {
        residual[index] = current[index] - mean_[index];
    }
    auto medianWork = residual;
    const auto middle = medianWork.begin() +
        static_cast<std::ptrdiff_t>(medianWork.size() / 2);
    std::nth_element(medianWork.begin(), middle, medianWork.end());
    const double commonShift = *middle;
    result.commonBrightnessShiftAdu = commonShift;

    std::vector<double> centered(residual.size());
    std::vector<double> significance(residual.size());
    std::size_t bestIndex = 0;
    double bestSignificance = 0.0;
    std::uint32_t positiveActive = 0;
    std::uint32_t negativeActive = 0;
    for (std::size_t index = 0; index < current.size(); ++index) {
        centered[index] = residual[index] - commonShift;
        const double noise = std::max(
            settings.minimumNoiseAdu,
            std::sqrt(std::max(0.0, varianceOrM2_[index])));
        significance[index] = centered[index] / noise;
        if (centered[index] >= settings.minimumDeltaAdu * 0.35 &&
            significance[index] >= settings.thresholdSigma * 0.35) {
            ++positiveActive;
        } else if (centered[index] <= -settings.minimumDeltaAdu * 0.35 &&
                   significance[index] <= -settings.thresholdSigma * 0.35) {
            ++negativeActive;
        }
        if (current[index] < 254.0 &&
            centered[index] >= settings.minimumDeltaAdu &&
            significance[index] > bestSignificance) {
            bestSignificance = significance[index];
            bestIndex = index;
        }
    }
    result.positiveActiveSamples = positiveActive;
    result.negativeActiveSamples = negativeActive;

    bool detected = bestSignificance >= settings.thresholdSigma &&
                    cooldownRemaining_ == 0;
    if (detected) {
        const auto allowedNegative = std::max<std::uint32_t>(
            2, static_cast<std::uint32_t>(std::ceil(
                positiveActive * settings.maximumNegativeToPositiveRatio)));
        if (positiveActive > settings.maximumActiveSamples ||
            negativeActive > allowedNegative) {
            detected = false;
            result.rejectedAsMotionOrBroadChange = true;
        }
    }
    if (detected) {
        const auto bestX = static_cast<std::uint32_t>(bestIndex % gridWidth_);
        const auto bestY = static_cast<std::uint32_t>(bestIndex / gridWidth_);
        std::uint32_t clusterSamples = 0;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int x = static_cast<int>(bestX) + dx;
                const int y = static_cast<int>(bestY) + dy;
                if (x < 0 || y < 0 || x >= static_cast<int>(gridWidth_) ||
                    y >= static_cast<int>(gridHeight_)) continue;
                const auto index = static_cast<std::size_t>(y) * gridWidth_ + x;
                if (centered[index] >= settings.minimumDeltaAdu * 0.35 &&
                    significance[index] >= settings.thresholdSigma * 0.35) {
                    ++clusterSamples;
                }
            }
        }
        detected = clusterSamples >= settings.minimumClusterSamples;
        if (detected) {
            ++eventCount_;
            cooldownRemaining_ = settings.cooldownFrames;
            result.detected = true;
            result.eventCount = eventCount_;
            result.x = std::min<double>(
                frameWidth_ - 1, bestX * stepX_ + stepX_ * 0.5);
            result.y = std::min<double>(
                frameHeight_ - 1, bestY * stepY_ + stepY_ * 0.5);
            result.deltaAdu = centered[bestIndex];
            result.significanceSigma = bestSignificance;
        }
    }
    if (cooldownRemaining_ > 0) --cooldownRemaining_;

    // A slow exponential update follows transparency and exposure drift. Skip
    // event pixels for the triggering frame so a real flash is not absorbed.
    const double alpha = 2.0 /
        (static_cast<double>(std::max<std::uint32_t>(30, baselineTarget_) * 10U) + 1.0);
    for (std::size_t index = 0; index < current.size(); ++index) {
        if (result.detected && centered[index] > settings.minimumDeltaAdu * 0.35) {
            continue;
        }
        const double delta = current[index] - mean_[index];
        mean_[index] += alpha * delta;
        varianceOrM2_[index] = (1.0 - alpha) *
            (varianceOrM2_[index] + alpha * delta * delta);
    }
    return result;
}

SpectralScanPlan planSpectralScan(const SpectralScanSettings& settings)
{
    if (!std::isfinite(settings.startWavelengthNanometers) ||
        !std::isfinite(settings.endWavelengthNanometers) ||
        !std::isfinite(settings.stepNanometers) || settings.stepNanometers <= 0.0 ||
        !std::isfinite(settings.exposureMilliseconds) ||
        settings.exposureMilliseconds <= 0.0 ||
        !std::isfinite(settings.intervalMilliseconds) ||
        settings.intervalMilliseconds < 0.0 || settings.integrationsPerPoint == 0 ||
        settings.startWavelengthNanometers < 1.0 ||
        settings.endWavelengthNanometers <= settings.startWavelengthNanometers) {
        throw std::invalid_argument("Invalid spectral scan settings");
    }
    const auto forwardCount = static_cast<std::uint64_t>(std::floor(
        (settings.endWavelengthNanometers - settings.startWavelengthNanometers) /
        settings.stepNanometers)) + 1U;
    if (forwardCount > 100'000U) {
        throw std::invalid_argument("Spectral scan contains too many points");
    }
    SpectralScanPlan plan;
    plan.spectralRangeNanometers = settings.endWavelengthNanometers -
                                    settings.startWavelengthNanometers;
    plan.points.reserve(static_cast<std::size_t>(
        settings.bidirectional && forwardCount > 1 ? forwardCount * 2U - 1U
                                                    : forwardCount));
    const double pointSeconds = settings.integrationsPerPoint *
        (settings.exposureMilliseconds + settings.intervalMilliseconds) / 1'000.0;
    const auto appendPoint = [&](double wavelength, bool reverse) {
        const auto index = static_cast<std::uint32_t>(plan.points.size());
        plan.points.push_back({index, wavelength, reverse, index * pointSeconds});
    };
    for (std::uint64_t index = 0; index < forwardCount; ++index) {
        appendPoint(std::min(
            settings.endWavelengthNanometers,
            settings.startWavelengthNanometers + index * settings.stepNanometers), false);
    }
    if (settings.bidirectional && forwardCount > 1) {
        for (std::uint64_t index = forwardCount - 1; index-- > 0;) {
            appendPoint(settings.startWavelengthNanometers +
                            index * settings.stepNanometers,
                        true);
        }
    }
    plan.totalIntegrations = static_cast<std::uint64_t>(plan.points.size()) *
                             settings.integrationsPerPoint;
    plan.estimatedDurationSeconds = plan.points.size() * pointSeconds;
    return plan;
}

SpectralLineMeasurement analyzeSpectralLine(
    double restWavelengthNanometers,
    double observedWavelengthNanometers,
    double fullWidthHalfMaximumNanometers)
{
    if (!std::isfinite(restWavelengthNanometers) ||
        !std::isfinite(observedWavelengthNanometers) ||
        !std::isfinite(fullWidthHalfMaximumNanometers) ||
        restWavelengthNanometers <= 0.0 || observedWavelengthNanometers <= 0.0 ||
        fullWidthHalfMaximumNanometers <= 0.0 ||
        fullWidthHalfMaximumNanometers > observedWavelengthNanometers) {
        throw std::invalid_argument("Invalid spectral line measurement");
    }
    constexpr double speedOfLightKilometersPerSecond = 299'792.458;
    const double ratio = observedWavelengthNanometers /
                         restWavelengthNanometers;
    const double ratioSquared = ratio * ratio;
    const double beta = (ratioSquared - 1.0) / (ratioSquared + 1.0);
    SpectralLineMeasurement result;
    result.restWavelengthNanometers = restWavelengthNanometers;
    result.observedWavelengthNanometers = observedWavelengthNanometers;
    result.wavelengthShiftNanometers = observedWavelengthNanometers -
                                      restWavelengthNanometers;
    result.fullWidthHalfMaximumNanometers = fullWidthHalfMaximumNanometers;
    result.resolvingPower = observedWavelengthNanometers /
                            fullWidthHalfMaximumNanometers;
    result.velocityResolutionKilometersPerSecond =
        speedOfLightKilometersPerSecond / result.resolvingPower;
    result.radialVelocityKilometersPerSecond =
        speedOfLightKilometersPerSecond * beta;
    return result;
}

DiskRadialProfile analyzeDiskRadialProfile(
    const Frame& frame, double centerX, double centerY, double radiusPixels,
    std::uint32_t radialBins)
{
    validateFrame(frame);
    if (!std::isfinite(centerX) || !std::isfinite(centerY) ||
        !std::isfinite(radiusPixels) || radiusPixels < 2.0 ||
        radialBins < 8 || radialBins > 1'024) {
        throw std::invalid_argument("Invalid disk radial profile settings");
    }
    DiskRadialProfile result;
    result.sequence = frame.descriptor.sequence;
    result.normalizedRadius.resize(radialBins);
    result.intensity.assign(radialBins, 0.0);
    std::vector<std::uint64_t> counts(radialBins, 0);
    std::array<double, 8> limbSectors{};
    std::array<std::uint64_t, 8> limbSectorCounts{};
    const auto totalPixels = static_cast<std::uint64_t>(frame.descriptor.width) *
                             frame.descriptor.height;
    const auto stride = static_cast<std::uint32_t>(std::max(
        1.0, std::ceil(std::sqrt(static_cast<double>(totalPixels) / 150'000.0))));
    double centerSum = 0.0, midSum = 0.0, limbSum = 0.0, outsideSum = 0.0;
    std::uint64_t centerCount = 0, midCount = 0, limbCount = 0, outsideCount = 0;
    constexpr double twoPi = 2.0 * std::numbers::pi;
    for (std::uint32_t y = 0; y < frame.descriptor.height; y += stride) {
        for (std::uint32_t x = 0; x < frame.descriptor.width; x += stride) {
            const double dx = static_cast<double>(x) - centerX;
            const double dy = static_cast<double>(y) - centerY;
            const double normalized = std::hypot(dx, dy) / radiusPixels;
            if (normalized > 1.30) continue;
            const double value = lumaAt(frame, x, y);
            const auto bin = std::min<std::uint32_t>(
                radialBins - 1U, static_cast<std::uint32_t>(
                    normalized / 1.30 * radialBins));
            result.intensity[bin] += value;
            ++counts[bin];
            if (normalized <= 0.25) {
                centerSum += value; ++centerCount;
            } else if (normalized >= 0.45 && normalized <= 0.65) {
                midSum += value; ++midCount;
            } else if (normalized >= 0.80 && normalized <= 0.98) {
                limbSum += value; ++limbCount;
                double angle = std::atan2(dy, dx);
                if (angle < 0.0) angle += twoPi;
                const auto sector = std::min<std::size_t>(
                    7U, static_cast<std::size_t>(angle / twoPi * 8.0));
                limbSectors[sector] += value;
                ++limbSectorCounts[sector];
            } else if (normalized >= 1.05 && normalized <= 1.25) {
                outsideSum += value; ++outsideCount;
            }
        }
    }
    for (std::uint32_t bin = 0; bin < radialBins; ++bin) {
        result.normalizedRadius[bin] = (static_cast<double>(bin) + 0.5) /
                                       radialBins * 1.30;
        if (counts[bin] > 0) result.intensity[bin] /= static_cast<double>(counts[bin]);
    }
    if (centerCount == 0 || midCount == 0 || limbCount == 0 || outsideCount == 0) {
        return result;
    }
    result.centerMean = centerSum / static_cast<double>(centerCount);
    result.midDiskMean = midSum / static_cast<double>(midCount);
    result.limbMean = limbSum / static_cast<double>(limbCount);
    result.outsideMean = outsideSum / static_cast<double>(outsideCount);
    result.limbContrast = (result.limbMean - result.outsideMean) /
                          std::max(1.0, result.limbMean);
    double strongestGradient = 0.0;
    for (std::uint32_t bin = 1; bin < radialBins; ++bin) {
        if (counts[bin] == 0 || counts[bin - 1U] == 0) continue;
        const double gradient = std::abs(result.intensity[bin] -
                                         result.intensity[bin - 1U]);
        if (gradient > strongestGradient) {
            strongestGradient = gradient;
            result.strongestEdgeRadius = result.normalizedRadius[bin];
        }
    }
    std::vector<double> sectorMeans;
    for (std::size_t sector = 0; sector < limbSectors.size(); ++sector) {
        if (limbSectorCounts[sector] > 0) {
            sectorMeans.push_back(limbSectors[sector] /
                                  static_cast<double>(limbSectorCounts[sector]));
        }
    }
    const double sectorMean = std::accumulate(
        sectorMeans.begin(), sectorMeans.end(), 0.0) /
        static_cast<double>(sectorMeans.size());
    double sectorSquare = 0.0;
    for (const double value : sectorMeans) {
        sectorSquare += (value - sectorMean) * (value - sectorMean);
    }
    result.limbAzimuthalNonUniformityPercent = sectorMean <= 0.0
        ? 0.0
        : std::sqrt(sectorSquare / static_cast<double>(sectorMeans.size())) /
              sectorMean * 100.0;
    result.valid = sectorMeans.size() >= 6 && strongestGradient > 0.0;
    return result;
}

AnnularSymmetryMeasurement analyzeAnnularSymmetry(
    const Frame& frame, double centerX, double centerY, double radiusPixels,
    double innerRadiusFraction, double outerRadiusFraction)
{
    validateFrame(frame);
    if (!std::isfinite(centerX) || !std::isfinite(centerY) ||
        !std::isfinite(radiusPixels) || radiusPixels < 3.0 ||
        !std::isfinite(innerRadiusFraction) ||
        !std::isfinite(outerRadiusFraction) || innerRadiusFraction < 0.0 ||
        outerRadiusFraction <= innerRadiusFraction || outerRadiusFraction > 1.0) {
        throw std::invalid_argument("Invalid annular symmetry settings");
    }
    AnnularSymmetryMeasurement result;
    result.sequence = frame.descriptor.sequence;
    const auto totalPixels = static_cast<std::uint64_t>(frame.descriptor.width) *
                             frame.descriptor.height;
    const auto stride = static_cast<std::uint32_t>(std::max(
        1.0, std::ceil(std::sqrt(static_cast<double>(totalPixels) / 150'000.0))));
    double backgroundSum = 0.0;
    std::uint64_t backgroundCount = 0;
    for (std::uint32_t y = 0; y < frame.descriptor.height; y += stride) {
        for (std::uint32_t x = 0; x < frame.descriptor.width; x += stride) {
            const double radius = std::hypot(
                static_cast<double>(x) - centerX,
                static_cast<double>(y) - centerY) / radiusPixels;
            if (radius >= 1.05 && radius <= 1.25) {
                backgroundSum += lumaAt(frame, x, y);
                ++backgroundCount;
            }
        }
    }
    if (backgroundCount == 0) return result;
    result.backgroundMean = backgroundSum / static_cast<double>(backgroundCount);

    constexpr std::size_t sectorCount = 16;
    constexpr double twoPi = 2.0 * std::numbers::pi;
    std::array<double, sectorCount> sectorSignals{};
    std::array<std::uint64_t, sectorCount> sectorSamples{};
    double weightedX = 0.0;
    double weightedY = 0.0;
    double totalWeight = 0.0;
    for (std::uint32_t y = 0; y < frame.descriptor.height; y += stride) {
        for (std::uint32_t x = 0; x < frame.descriptor.width; x += stride) {
            const double dx = static_cast<double>(x) - centerX;
            const double dy = static_cast<double>(y) - centerY;
            const double normalizedRadius = std::hypot(dx, dy) / radiusPixels;
            if (normalizedRadius > outerRadiusFraction) continue;
            const double signal = std::max(0.0,
                lumaAt(frame, x, y) - result.backgroundMean);
            weightedX += static_cast<double>(x) * signal;
            weightedY += static_cast<double>(y) * signal;
            totalWeight += signal;
            if (normalizedRadius < innerRadiusFraction) continue;
            double angle = std::atan2(dy, dx);
            if (angle < 0.0) angle += twoPi;
            const auto sector = std::min<std::size_t>(
                sectorCount - 1,
                static_cast<std::size_t>(angle / twoPi * sectorCount));
            sectorSignals[sector] += signal;
            ++sectorSamples[sector];
        }
    }
    if (totalWeight <= 0.0) return result;
    result.photocenterX = weightedX / totalWeight;
    result.photocenterY = weightedY / totalWeight;
    result.offsetX = result.photocenterX - centerX;
    result.offsetY = result.photocenterY - centerY;
    result.offsetPixels = std::hypot(result.offsetX, result.offsetY);
    result.offsetPercentRadius = result.offsetPixels / radiusPixels * 100.0;
    std::vector<double> sectorMeans;
    sectorMeans.reserve(sectorCount);
    for (std::size_t index = 0; index < sectorCount; ++index) {
        if (sectorSamples[index] > 0) {
            sectorMeans.push_back(sectorSignals[index] /
                                  static_cast<double>(sectorSamples[index]));
        }
    }
    if (sectorMeans.size() < 12) return result;
    result.annularSignalMean = std::accumulate(
        sectorMeans.begin(), sectorMeans.end(), 0.0) /
        static_cast<double>(sectorMeans.size());
    double squareSum = 0.0;
    for (const double value : sectorMeans) {
        const double delta = value - result.annularSignalMean;
        squareSum += delta * delta;
    }
    result.annularNonUniformityPercent = result.annularSignalMean <= 0.0
        ? 0.0
        : std::sqrt(squareSum / static_cast<double>(sectorMeans.size())) /
              result.annularSignalMean * 100.0;
    result.valid = result.annularSignalMean > 0.0;
    return result;
}

double celestialPolePositionAngleDegrees(
    double targetRightAscensionHours, double targetDeclinationDegrees,
    double poleRightAscensionDegrees, double poleDeclinationDegrees)
{
    if (!std::isfinite(targetRightAscensionHours) ||
        !std::isfinite(targetDeclinationDegrees) ||
        !std::isfinite(poleRightAscensionDegrees) ||
        !std::isfinite(poleDeclinationDegrees) ||
        targetDeclinationDegrees < -90.0 || targetDeclinationDegrees > 90.0 ||
        poleDeclinationDegrees < -90.0 || poleDeclinationDegrees > 90.0) {
        throw std::invalid_argument("Invalid celestial pole coordinates");
    }
    constexpr double toRadians = std::numbers::pi / 180.0;
    const double targetRa = targetRightAscensionHours * 15.0 * toRadians;
    const double targetDec = targetDeclinationDegrees * toRadians;
    const double poleRa = poleRightAscensionDegrees * toRadians;
    const double poleDec = poleDeclinationDegrees * toRadians;
    const double deltaRa = std::remainder(poleRa - targetRa,
                                          2.0 * std::numbers::pi);
    const double east = std::sin(deltaRa);
    const double north = std::tan(poleDec) * std::cos(targetDec) -
                         std::sin(targetDec) * std::cos(deltaRa);
    return std::remainder(std::atan2(east, north) / toRadians, 360.0);
}

LunarOrientationResult estimateLunarOrientation(
    const Frame& frame, double centerX, double centerY, double radiusPixels,
    bool mirrored)
{
    validateFrame(frame);
    if (!std::isfinite(centerX) || !std::isfinite(centerY) ||
        !std::isfinite(radiusPixels) || radiusPixels < 35.0) {
        throw std::invalid_argument("Invalid lunar orientation geometry");
    }

    struct Landmark {
        double longitudeDegrees;
        double latitudeDegrees;
        double contrastSign; // -1 dark mare, +1 bright crater/highland.
        double weight;
    };
    // A deliberately sparse set of large, stable albedo structures.  Small
    // craters are avoided because seeing and wavelength change their response.
    static constexpr std::array<Landmark, 24> landmarks{{
        {-15.0, 32.8, -1.0, 1.35}, // Mare Imbrium
        {17.5, 28.0, -1.0, 1.15},  // Mare Serenitatis
        {31.4, 8.5, -1.0, 1.25},   // Mare Tranquillitatis
        {59.1, 17.0, -1.0, 1.15},  // Mare Crisium
        {50.0, -7.8, -1.0, 0.95},  // Mare Fecunditatis
        {35.0, -15.0, -1.0, 0.90}, // Mare Nectaris
        {-15.0, -21.0, -1.0, 1.00},// Mare Nubium
        {-39.0, -24.0, -1.0, 1.00},// Mare Humorum
        {-45.0, 18.0, -1.0, 1.10}, // Oceanus Procellarum
        {-68.0, -5.0, -1.0, 0.75}, // Grimaldi region
        {-11.22, -43.31, 1.0, 0.90}, // Tycho/ray system
        {-47.4, 23.7, 1.0, 0.75},    // Aristarchus plateau
        {-20.08, 9.62, 1.0, 0.95},   // Copernicus
        {-9.30, 51.60, -0.7, 0.70},  // Plato floor
        {-38.01, 8.12, 1.0, 0.65},   // Kepler
        {-14.4, -58.4, 0.7, 0.70},   // Clavius rim complex
        {61.0, -8.9, -0.6, 0.65},    // Langrenus floor
        {60.4, -25.3, -0.6, 0.65},   // Petavius floor
        {-39.9, -17.5, -0.7, 0.65},  // Gassendi floor
        {-2.8, -13.4, -0.7, 0.60},   // Alphonsus floor
        {-1.8, -9.2, -0.7, 0.65},    // Ptolemaeus floor
        {-4.0, 29.7, -0.7, 0.60},    // Archimedes floor
        {-11.3, 14.5, 1.0, 0.60},    // Eratosthenes
        {-55.3, -44.4, -0.6, 0.55},  // Schickard floor
    }};

    double diskSum = 0.0;
    double diskSquare = 0.0;
    std::uint64_t diskCount = 0;
    const auto stride = static_cast<std::uint32_t>(std::max(1.0,
        std::floor(radiusPixels / 140.0)));
    const int left = std::max(0, static_cast<int>(std::floor(centerX - radiusPixels)));
    const int right = std::min(static_cast<int>(frame.descriptor.width) - 1,
                               static_cast<int>(std::ceil(centerX + radiusPixels)));
    const int top = std::max(0, static_cast<int>(std::floor(centerY - radiusPixels)));
    const int bottom = std::min(static_cast<int>(frame.descriptor.height) - 1,
                                static_cast<int>(std::ceil(centerY + radiusPixels)));
    for (int y = top; y <= bottom; y += static_cast<int>(stride)) {
        for (int x = left; x <= right; x += static_cast<int>(stride)) {
            if (std::hypot(x - centerX, y - centerY) > radiusPixels * 0.93) continue;
            const double value = lumaAt(frame, static_cast<std::uint32_t>(x),
                                        static_cast<std::uint32_t>(y));
            diskSum += value;
            diskSquare += value * value;
            ++diskCount;
        }
    }
    LunarOrientationResult result;
    if (diskCount < 500) return result;
    const double sampledArea = static_cast<double>(diskCount) * stride * stride;
    result.visibleFraction = std::clamp(
        sampledArea / (std::numbers::pi * radiusPixels * radiusPixels * 0.93 * 0.93),
        0.0, 1.0);
    result.partialFrame = result.visibleFraction < 0.97;
    const double diskMean = diskSum / static_cast<double>(diskCount);
    const double diskVariance = std::max(
        0.0, diskSquare / static_cast<double>(diskCount) - diskMean * diskMean);
    const double diskSigma = std::sqrt(diskVariance);
    if (diskSigma < 2.0) return result;

    const auto localContrast = [&](double x, double y) -> std::optional<double> {
        const double inner = std::max(2.0, radiusPixels * 0.030);
        const double annulusInner = std::max(inner + 1.0, radiusPixels * 0.060);
        const double annulusOuter = std::max(annulusInner + 1.0,
                                             radiusPixels * 0.105);
        const int sampleLeft = std::max(0, static_cast<int>(std::floor(x - annulusOuter)));
        const int sampleRight = std::min(static_cast<int>(frame.descriptor.width) - 1,
                                         static_cast<int>(std::ceil(x + annulusOuter)));
        const int sampleTop = std::max(0, static_cast<int>(std::floor(y - annulusOuter)));
        const int sampleBottom = std::min(static_cast<int>(frame.descriptor.height) - 1,
                                          static_cast<int>(std::ceil(y + annulusOuter)));
        const int sampleStride = std::max(1, static_cast<int>(radiusPixels / 90.0));
        double innerSum = 0.0, ringSum = 0.0;
        int innerCount = 0, ringCount = 0;
        for (int py = sampleTop; py <= sampleBottom; py += sampleStride) {
            for (int px = sampleLeft; px <= sampleRight; px += sampleStride) {
                const double distance = std::hypot(px - x, py - y);
                const double value = lumaAt(frame, static_cast<std::uint32_t>(px),
                                            static_cast<std::uint32_t>(py));
                if (distance <= inner) {
                    innerSum += value;
                    ++innerCount;
                } else if (distance >= annulusInner && distance <= annulusOuter) {
                    ringSum += value;
                    ++ringCount;
                }
            }
        }
        const double strideSquared = static_cast<double>(sampleStride * sampleStride);
        const double expectedInner = std::numbers::pi * inner * inner / strideSquared;
        const double expectedRing = std::numbers::pi *
            (annulusOuter * annulusOuter - annulusInner * annulusInner) /
            strideSquared;
        if (innerCount < std::max(3.0, expectedInner * 0.42) ||
            ringCount < std::max(8.0, expectedRing * 0.42)) {
            return std::nullopt;
        }
        return (innerSum / innerCount - ringSum / ringCount) / diskSigma;
    };

    struct Candidate {
        double angle{};
        bool mirrored{};
        double score{-std::numeric_limits<double>::infinity()};
        std::uint32_t matched{};
    };
    const auto evaluate = [&](double clockwiseDegrees, bool mirrored) {
        const double angle = clockwiseDegrees * std::numbers::pi / 180.0;
        const double cosine = std::cos(angle);
        const double sine = std::sin(angle);
        double weightedScore = 0.0;
        double weightSum = 0.0;
        std::uint32_t matched = 0;
        for (const auto& landmark : landmarks) {
            const double longitude = landmark.longitudeDegrees *
                                     std::numbers::pi / 180.0;
            const double latitude = landmark.latitudeDegrees *
                                    std::numbers::pi / 180.0;
            double x = std::cos(latitude) * std::sin(longitude);
            const double y = -std::sin(latitude);
            if (mirrored) x = -x;
            const double rotatedX = x * cosine - y * sine;
            const double rotatedY = x * sine + y * cosine;
            if (std::hypot(rotatedX, rotatedY) > 0.91) continue;
            const auto contrast = localContrast(
                centerX + rotatedX * radiusPixels,
                centerY + rotatedY * radiusPixels);
            if (!contrast || std::abs(*contrast) < 0.055) continue;
            weightedScore += landmark.contrastSign * *contrast * landmark.weight;
            weightSum += landmark.weight;
            ++matched;
        }
        return Candidate{clockwiseDegrees, mirrored,
                         weightSum > 0.0 ? weightedScore / weightSum : -1.0,
                         matched};
    };

    std::vector<Candidate> coarse;
    coarse.reserve(180);
    for (int angle = -180; angle < 180; angle += 2) {
        coarse.push_back(evaluate(static_cast<double>(angle), mirrored));
    }
    std::ranges::sort(coarse, [](const Candidate& left, const Candidate& right) {
        return left.score > right.score;
    });
    if (coarse.empty()) return result;
    Candidate best = coarse.front();
    for (double angle = best.angle - 2.0; angle <= best.angle + 2.0001;
         angle += 0.1) {
        const auto refined = evaluate(angle, best.mirrored);
        if (refined.score > best.score) best = refined;
    }
    Candidate runnerUp;
    for (const auto& candidate : coarse) {
        const double separation = std::abs(std::remainder(
            candidate.angle - best.angle, 360.0));
        if (separation >= 12.0) {
            runnerUp = candidate;
            break;
        }
    }
    const double margin = best.score - runnerUp.score;
    result.northClockwiseDegrees = std::remainder(best.angle, 360.0);
    result.mirrored = best.mirrored;
    result.score = best.score;
    result.confidence = std::clamp(
        margin / std::max(0.15, std::abs(best.score)), 0.0, 1.0);
    result.matchedFeatures = best.matched;
    const std::uint32_t requiredMatches = result.partialFrame ? 4U : 8U;
    const double requiredScore = result.partialFrame ? 0.13 : 0.10;
    const double requiredMargin = result.partialFrame ? 0.025 : 0.015;
    result.valid = best.matched >= requiredMatches &&
                   best.score >= requiredScore && margin >= requiredMargin;
    return result;
}

} // namespace planetcapture
