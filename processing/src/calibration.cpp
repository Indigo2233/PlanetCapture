#include "planetcapture/processing/calibration.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace planetcapture {
namespace {

std::size_t channels(PixelFormat format)
{
    return format == PixelFormat::Rgb24 || format == PixelFormat::Bgr24 ? 3U : 1U;
}

std::vector<double> decode(const Frame& frame)
{
    if (!frame.data || frame.descriptor.width == 0 || frame.descriptor.height == 0) {
        throw std::invalid_argument("Calibration frame is empty");
    }
    const auto required = static_cast<std::size_t>(frame.descriptor.strideBytes) *
                          frame.descriptor.height;
    const auto minimumStride = static_cast<std::uint64_t>(frame.descriptor.width) *
                               bytesPerPixel(frame.descriptor.pixelFormat);
    if (frame.descriptor.strideBytes < minimumStride || frame.data->size() < required) {
        throw std::invalid_argument("Calibration frame buffer is truncated");
    }
    const auto componentCount = static_cast<std::size_t>(frame.descriptor.width) *
                                frame.descriptor.height * channels(frame.descriptor.pixelFormat);
    std::vector<double> result(componentCount);
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(frame.data->data());
    const bool sixteen = frame.descriptor.pixelFormat == PixelFormat::Mono16 ||
                         frame.descriptor.pixelFormat == PixelFormat::Raw16;
    const auto components = channels(frame.descriptor.pixelFormat);
    for (std::uint32_t y = 0; y < frame.descriptor.height; ++y) {
        const auto row = static_cast<std::size_t>(y) * frame.descriptor.strideBytes;
        for (std::uint32_t x = 0; x < frame.descriptor.width; ++x) {
            for (std::size_t channel = 0; channel < components; ++channel) {
                const auto output = (static_cast<std::size_t>(y) * frame.descriptor.width + x) *
                                        components + channel;
                if (sixteen) {
                    const auto offset = row + static_cast<std::size_t>(x) * 2U;
                    result[output] = static_cast<std::uint16_t>(bytes[offset]) |
                                     (static_cast<std::uint16_t>(bytes[offset + 1U]) << 8U);
                } else {
                    result[output] = bytes[row + static_cast<std::size_t>(x) * components + channel];
                }
            }
        }
    }
    return result;
}

Frame encodeLike(const Frame& source, const std::vector<double>& samples)
{
    Frame output;
    output.descriptor = source.descriptor;
    output.data = std::make_shared<std::vector<std::byte>>(
        static_cast<std::size_t>(source.descriptor.strideBytes) * source.descriptor.height,
        std::byte{0});
    auto* bytes = reinterpret_cast<std::uint8_t*>(output.data->data());
    const bool sixteen = source.descriptor.pixelFormat == PixelFormat::Mono16 ||
                         source.descriptor.pixelFormat == PixelFormat::Raw16;
    const auto components = channels(source.descriptor.pixelFormat);
    const double maximum = sixteen ? 65'535.0 : 255.0;
    for (std::uint32_t y = 0; y < source.descriptor.height; ++y) {
        const auto row = static_cast<std::size_t>(y) * source.descriptor.strideBytes;
        for (std::uint32_t x = 0; x < source.descriptor.width; ++x) {
            for (std::size_t channel = 0; channel < components; ++channel) {
                const auto index = (static_cast<std::size_t>(y) * source.descriptor.width + x) *
                                       components + channel;
                const auto value = static_cast<std::uint32_t>(
                    std::lround(std::clamp(samples[index], 0.0, maximum)));
                if (sixteen) {
                    const auto offset = row + static_cast<std::size_t>(x) * 2U;
                    bytes[offset] = static_cast<std::uint8_t>(value & 0xFFU);
                    bytes[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
                } else {
                    bytes[row + static_cast<std::size_t>(x) * components + channel] =
                        static_cast<std::uint8_t>(value);
                }
            }
        }
    }
    return output;
}

bool matches(const CalibrationPipeline::Reference& reference, const Frame& frame)
{
    return reference.width == frame.descriptor.width &&
           reference.height == frame.descriptor.height &&
           reference.format == frame.descriptor.pixelFormat;
}

CalibrationPipeline::Reference makeReference(const Frame& frame)
{
    return {frame.descriptor.width, frame.descriptor.height,
            frame.descriptor.pixelFormat, decode(frame)};
}

} // namespace

std::vector<std::pair<std::uint32_t, std::uint32_t>> detectHotPixels(
    const Frame& darkFrame, double thresholdSigma, std::size_t maximumPixels)
{
    if (!std::isfinite(thresholdSigma) || thresholdSigma < 2.0 ||
        thresholdSigma > 100.0 || maximumPixels == 0) {
        throw std::invalid_argument("Invalid hot-pixel detection settings");
    }
    const auto samples = decode(darkFrame);
    const auto componentCount = channels(darkFrame.descriptor.pixelFormat);
    const auto pixelCount = static_cast<std::size_t>(darkFrame.descriptor.width) *
                            darkFrame.descriptor.height;
    std::vector<double> brightness(pixelCount, 0.0);
    for (std::size_t pixel = 0; pixel < pixelCount; ++pixel) {
        for (std::size_t channel = 0; channel < componentCount; ++channel) {
            brightness[pixel] = std::max(
                brightness[pixel], samples[pixel * componentCount + channel]);
        }
    }
    auto medianWork = brightness;
    const auto middle = medianWork.begin() +
        static_cast<std::ptrdiff_t>(medianWork.size() / 2U);
    std::nth_element(medianWork.begin(), middle, medianWork.end());
    const double median = *middle;
    for (auto& value : medianWork) value = std::abs(value - median);
    const auto deviationMiddle = medianWork.begin() +
        static_cast<std::ptrdiff_t>(medianWork.size() / 2U);
    std::nth_element(medianWork.begin(), deviationMiddle, medianWork.end());
    const double robustNoise = 1.4826 * *deviationMiddle;
    const bool sixteen = darkFrame.descriptor.pixelFormat == PixelFormat::Mono16 ||
                         darkFrame.descriptor.pixelFormat == PixelFormat::Raw16;
    const double minimumNoise = sixteen ? 16.0 : 1.0;
    const double threshold = median + thresholdSigma *
                             std::max(robustNoise, minimumNoise);
    std::vector<std::pair<double, std::size_t>> candidates;
    for (std::size_t pixel = 0; pixel < brightness.size(); ++pixel) {
        if (brightness[pixel] > threshold) candidates.push_back({brightness[pixel], pixel});
    }
    std::ranges::sort(candidates, [](const auto& left, const auto& right) {
        return left.first > right.first;
    });
    if (candidates.size() > maximumPixels) candidates.resize(maximumPixels);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> result;
    result.reserve(candidates.size());
    for (const auto& [value, pixel] : candidates) {
        static_cast<void>(value);
        result.emplace_back(
            static_cast<std::uint32_t>(pixel % darkFrame.descriptor.width),
            static_cast<std::uint32_t>(pixel / darkFrame.descriptor.width));
    }
    return result;
}

void CalibrationPipeline::setDarkReference(const Frame& frame)
{
    auto reference = makeReference(frame);
    if (flat_ && (flat_->width != reference.width || flat_->height != reference.height ||
                  flat_->format != reference.format)) {
        throw std::invalid_argument("Dark reference does not match the flat reference");
    }
    dark_ = std::move(reference);
}

void CalibrationPipeline::setFlatReference(const Frame& frame)
{
    auto reference = makeReference(frame);
    if (dark_ && (dark_->width != reference.width || dark_->height != reference.height ||
                  dark_->format != reference.format)) {
        throw std::invalid_argument("Flat reference does not match the dark reference");
    }
    flat_ = std::move(reference);
}

void CalibrationPipeline::setBadPixels(
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pixels)
{
    badPixels_ = std::move(pixels);
}

void CalibrationPipeline::clear()
{
    dark_.reset();
    flat_.reset();
    badPixels_.clear();
}

bool CalibrationPipeline::hasDark() const noexcept { return dark_.has_value(); }
bool CalibrationPipeline::hasFlat() const noexcept { return flat_.has_value(); }
std::size_t CalibrationPipeline::badPixelCount() const noexcept { return badPixels_.size(); }

bool CalibrationPipeline::compatible(const Frame& frame) const noexcept
{
    return (!dark_ || matches(*dark_, frame)) && (!flat_ || matches(*flat_, frame));
}

Frame CalibrationPipeline::apply(const Frame& frame) const
{
    if (!compatible(frame)) {
        throw std::invalid_argument("Calibration references do not match the source frame");
    }
    auto values = decode(frame);
    std::vector<double> flatMeans(channels(frame.descriptor.pixelFormat), 1.0);
    if (flat_) {
        std::fill(flatMeans.begin(), flatMeans.end(), 0.0);
        const auto components = flatMeans.size();
        for (std::size_t index = 0; index < flat_->samples.size(); ++index) {
            const double dark = dark_ ? dark_->samples[index] : 0.0;
            flatMeans[index % components] += std::max(0.0, flat_->samples[index] - dark);
        }
        const auto pixels = flat_->samples.size() / components;
        for (auto& mean : flatMeans) {
            mean /= static_cast<double>(pixels);
        }
    }
    const auto components = flatMeans.size();
    for (std::size_t index = 0; index < values.size(); ++index) {
        const double dark = dark_ ? dark_->samples[index] : 0.0;
        values[index] = std::max(0.0, values[index] - dark);
        if (flat_) {
            const double response = std::max(1.0, flat_->samples[index] - dark);
            values[index] *= flatMeans[index % components] / response;
        }
    }

    for (const auto& [x, y] : badPixels_) {
        if (x >= frame.descriptor.width || y >= frame.descriptor.height) {
            continue;
        }
        for (std::size_t channel = 0; channel < components; ++channel) {
            double sum = 0.0;
            std::size_t count = 0;
            constexpr std::array<std::pair<int, int>, 4> neighbours{{
                {-1, 0}, {1, 0}, {0, -1}, {0, 1}}};
            for (const auto& [dx, dy] : neighbours) {
                const int nx = static_cast<int>(x) + dx;
                const int ny = static_cast<int>(y) + dy;
                if (nx >= 0 && ny >= 0 && nx < static_cast<int>(frame.descriptor.width) &&
                    ny < static_cast<int>(frame.descriptor.height)) {
                    const auto neighbour = (static_cast<std::size_t>(ny) *
                                                frame.descriptor.width + nx) * components + channel;
                    sum += values[neighbour];
                    ++count;
                }
            }
            if (count > 0) {
                const auto index = (static_cast<std::size_t>(y) * frame.descriptor.width + x) *
                                       components + channel;
                values[index] = sum / static_cast<double>(count);
            }
        }
    }
    return encodeLike(frame, values);
}

} // namespace planetcapture
