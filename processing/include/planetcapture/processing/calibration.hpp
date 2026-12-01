#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace planetcapture {

[[nodiscard]] std::vector<std::pair<std::uint32_t, std::uint32_t>> detectHotPixels(
    const Frame& darkFrame,
    double thresholdSigma = 8.0,
    std::size_t maximumPixels = 10'000);

class CalibrationPipeline {
public:
    struct Reference {
        std::uint32_t width{};
        std::uint32_t height{};
        PixelFormat format{PixelFormat::Mono8};
        std::vector<double> samples;
    };

    void setDarkReference(const Frame& frame);
    void setFlatReference(const Frame& frame);
    void setBadPixels(std::vector<std::pair<std::uint32_t, std::uint32_t>> pixels);
    void clear();

    [[nodiscard]] bool hasDark() const noexcept;
    [[nodiscard]] bool hasFlat() const noexcept;
    [[nodiscard]] std::size_t badPixelCount() const noexcept;
    [[nodiscard]] bool compatible(const Frame& frame) const noexcept;
    [[nodiscard]] Frame apply(const Frame& frame) const;

private:
    std::optional<Reference> dark_;
    std::optional<Reference> flat_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> badPixels_;
};

} // namespace planetcapture
