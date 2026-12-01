#include "planetcapture/processing/live_stack.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace planetcapture {
namespace {

std::size_t components(PixelFormat format)
{
    return format == PixelFormat::Rgb24 || format == PixelFormat::Bgr24 ? 3U : 1U;
}

double readComponent(const Frame& frame, std::uint32_t x, std::uint32_t y, std::size_t channel)
{
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(frame.data->data());
    const auto row = static_cast<std::size_t>(y) * frame.descriptor.strideBytes;
    if (frame.descriptor.pixelFormat == PixelFormat::Mono16 ||
        frame.descriptor.pixelFormat == PixelFormat::Raw16) {
        const auto offset = row + static_cast<std::size_t>(x) * 2U;
        return static_cast<std::uint16_t>(bytes[offset]) |
               (static_cast<std::uint16_t>(bytes[offset + 1U]) << 8U);
    }
    return bytes[row + static_cast<std::size_t>(x) * components(frame.descriptor.pixelFormat) +
                 channel];
}

} // namespace

void LiveStackAccumulator::setSettings(const LiveStackSettings& settings)
{
    if (!std::isfinite(settings.rejectionSigma) || settings.rejectionSigma < 1.0 ||
        settings.rejectionSigma > 20.0 || settings.warmupFrames < 2 ||
        settings.warmupFrames > 1'000 || !std::isfinite(settings.minimumNoiseAdu) ||
        settings.minimumNoiseAdu <= 0.0 ||
        !std::isfinite(settings.maximumNormalizationFactor) ||
        settings.maximumNormalizationFactor < 1.0 ||
        settings.maximumNormalizationFactor > 10.0) {
        throw std::invalid_argument("Invalid live stack rejection settings");
    }
    settings_ = settings;
}

const LiveStackSettings& LiveStackAccumulator::settings() const noexcept
{
    return settings_;
}

void LiveStackAccumulator::reset() noexcept
{
    descriptor_ = {};
    sums_.clear();
    squaredSums_.clear();
    weights_.clear();
    frameCount_ = 0;
    acceptedSamples_ = 0;
    rejectedSamples_ = 0;
    referenceMean_ = 0.0;
    latestNormalizationFactor_ = 1.0;
}

void LiveStackAccumulator::add(const Frame& frame, int offsetX, int offsetY)
{
    if (!frame.data || frame.descriptor.width == 0 || frame.descriptor.height == 0) {
        throw std::invalid_argument("Cannot stack an empty frame");
    }
    const auto minimumStride = static_cast<std::uint64_t>(frame.descriptor.width) *
                               bytesPerPixel(frame.descriptor.pixelFormat);
    const auto requiredBytes = static_cast<std::uint64_t>(frame.descriptor.strideBytes) *
                               frame.descriptor.height;
    if (frame.descriptor.strideBytes < minimumStride ||
        frame.data->size() < requiredBytes) {
        throw std::invalid_argument("Live stack frame buffer is truncated");
    }
    const auto channelCount = components(frame.descriptor.pixelFormat);
    const auto sampleCount = static_cast<std::size_t>(frame.descriptor.width) *
                             frame.descriptor.height * channelCount;
    if (frameCount_ == 0) {
        descriptor_ = frame.descriptor;
        sums_.assign(sampleCount, 0.0);
        squaredSums_.assign(sampleCount, 0.0);
        weights_.assign(sampleCount, 0);
    } else if (descriptor_.width != frame.descriptor.width ||
               descriptor_.height != frame.descriptor.height ||
               descriptor_.pixelFormat != frame.descriptor.pixelFormat ||
               descriptor_.bayerPattern != frame.descriptor.bayerPattern) {
        throw std::invalid_argument("Live stack frame layout changed");
    }
    double normalizationFactor = 1.0;
    if (settings_.normalizeFrameBrightness) {
        double sum = 0.0;
        std::uint64_t count = 0;
        const auto step = std::max<std::uint32_t>(
            1, static_cast<std::uint32_t>(std::sqrt(
                static_cast<double>(frame.descriptor.width) *
                frame.descriptor.height / 65'536.0)));
        for (std::uint32_t y = 0; y < frame.descriptor.height; y += step) {
            for (std::uint32_t x = 0; x < frame.descriptor.width; x += step) {
                for (std::size_t channel = 0; channel < channelCount; ++channel) {
                    sum += readComponent(frame, x, y, channel);
                    ++count;
                }
            }
        }
        const double frameMean = count == 0 ? 0.0 : sum / static_cast<double>(count);
        if (referenceMean_ <= 0.0 && frameMean > 0.0) referenceMean_ = frameMean;
        if (referenceMean_ > 0.0 && frameMean > 0.0) {
            normalizationFactor = std::clamp(
                referenceMean_ / frameMean,
                1.0 / settings_.maximumNormalizationFactor,
                settings_.maximumNormalizationFactor);
        }
    }
    latestNormalizationFactor_ = normalizationFactor;
    for (std::uint32_t y = 0; y < frame.descriptor.height; ++y) {
        for (std::uint32_t x = 0; x < frame.descriptor.width; ++x) {
            const int targetX = static_cast<int>(x) - offsetX;
            const int targetY = static_cast<int>(y) - offsetY;
            if (targetX < 0 || targetY < 0 ||
                targetX >= static_cast<int>(frame.descriptor.width) ||
                targetY >= static_cast<int>(frame.descriptor.height)) {
                continue;
            }
            for (std::size_t channel = 0; channel < channelCount; ++channel) {
                const auto index = (static_cast<std::size_t>(targetY) *
                                        frame.descriptor.width + targetX) * channelCount + channel;
                const auto value = readComponent(frame, x, y, channel) *
                                   normalizationFactor;
                if (settings_.mode == LiveStackMode::SigmaClipped &&
                    weights_[index] >= settings_.warmupFrames) {
                    const auto count = static_cast<double>(weights_[index]);
                    const auto mean = sums_[index] / count;
                    const auto variance = std::max(
                        0.0, squaredSums_[index] / count - mean * mean);
                    const auto noise = std::max(
                        std::sqrt(variance), settings_.minimumNoiseAdu);
                    if (std::abs(value - mean) > settings_.rejectionSigma * noise) {
                        ++rejectedSamples_;
                        continue;
                    }
                }
                sums_[index] += value;
                squaredSums_[index] += value * value;
                ++weights_[index];
                ++acceptedSamples_;
            }
        }
    }
    descriptor_.sequence = frame.descriptor.sequence;
    descriptor_.receivedAt = frame.descriptor.receivedAt;
    descriptor_.utcReceivedAt = frame.descriptor.utcReceivedAt;
    ++frameCount_;
}

std::uint64_t LiveStackAccumulator::frameCount() const noexcept { return frameCount_; }
bool LiveStackAccumulator::empty() const noexcept { return frameCount_ == 0; }

LiveStackStatistics LiveStackAccumulator::statistics() const noexcept
{
    LiveStackStatistics result;
    result.frames = frameCount_;
    result.acceptedSamples = acceptedSamples_;
    result.rejectedSamples = rejectedSamples_;
    const auto total = acceptedSamples_ + rejectedSamples_;
    result.rejectedPercent = total == 0
        ? 0.0
        : static_cast<double>(rejectedSamples_) * 100.0 / static_cast<double>(total);
    result.latestNormalizationFactor = latestNormalizationFactor_;
    return result;
}

Frame LiveStackAccumulator::averageFrame() const
{
    if (empty()) {
        throw std::logic_error("Live stack is empty");
    }
    Frame output;
    output.descriptor = descriptor_;
    output.data = std::make_shared<std::vector<std::byte>>(
        static_cast<std::size_t>(descriptor_.strideBytes) * descriptor_.height,
        std::byte{0});
    auto* bytes = reinterpret_cast<std::uint8_t*>(output.data->data());
    const auto channelCount = components(descriptor_.pixelFormat);
    const bool sixteen = descriptor_.pixelFormat == PixelFormat::Mono16 ||
                         descriptor_.pixelFormat == PixelFormat::Raw16;
    const double maximum = sixteen ? 65'535.0 : 255.0;
    for (std::uint32_t y = 0; y < descriptor_.height; ++y) {
        const auto row = static_cast<std::size_t>(y) * descriptor_.strideBytes;
        for (std::uint32_t x = 0; x < descriptor_.width; ++x) {
            for (std::size_t channel = 0; channel < channelCount; ++channel) {
                const auto index = (static_cast<std::size_t>(y) * descriptor_.width + x) *
                                       channelCount + channel;
                const auto value = static_cast<std::uint32_t>(std::clamp(
                    weights_[index] == 0 ? 0.0 : sums_[index] / weights_[index],
                    0.0, maximum));
                if (sixteen) {
                    const auto offset = row + static_cast<std::size_t>(x) * 2U;
                    bytes[offset] = static_cast<std::uint8_t>(value & 0xFFU);
                    bytes[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
                } else {
                    bytes[row + static_cast<std::size_t>(x) * channelCount + channel] =
                        static_cast<std::uint8_t>(value);
                }
            }
        }
    }
    return output;
}

} // namespace planetcapture
