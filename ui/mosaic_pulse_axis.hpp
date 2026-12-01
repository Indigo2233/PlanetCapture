#pragma once
#include <algorithm>
#include <cmath>

namespace planetcapture::ui {
// Learned only within one mosaic run. Never persist a guide polarity across
// reconnection or a meridian flip. Nominal ASCOM E/N is positive RA/Dec, but
// the first bounded pulse must verify what this driver actually does.
struct MosaicPulseAxis {
    int polarity{1};
    bool calibrated{};
    double rateScale{1.0};

    enum class Observation { Unresolved, Calibrated, Reversed, Consistent, Unsafe };
    Observation observe(double coordinateDelta, int nominalDirection,
                        double nominalTravel)
    {
        if (!std::isfinite(coordinateDelta) || !std::isfinite(nominalTravel) || nominalTravel <= 0)
            return Observation::Unsafe;
        // Sub-arcsecond readout quantization is not evidence of reversed
        // direction. The controller may try another bounded pulse, not GoTo.
        if (std::abs(coordinateDelta) < 1.0 / 3600.0) return Observation::Unresolved;
        const double response = coordinateDelta / (nominalDirection * nominalTravel);
        if (std::abs(response) > 4.0) return Observation::Unsafe;
        const int observedPolarity = response < 0 ? -1 : 1;
        if (calibrated && observedPolarity != polarity) return Observation::Unsafe;
        const bool first = !calibrated;
        const bool reversed = first && observedPolarity != polarity;
        polarity = observedPolarity;
        calibrated = true;
        rateScale = std::clamp(std::abs(response), .25, 4.0);
        return reversed ? Observation::Reversed : first ? Observation::Calibrated : Observation::Consistent;
    }

    int directionSign(double axisError) const { return (axisError > 0 ? 1 : -1) * polarity; }
    int durationMilliseconds(double axisError, double nominalRate) const
    {
        const double rate = nominalRate * rateScale;
        const double seconds = std::min(std::abs(axisError) * .7, .005) / rate;
        return std::clamp(static_cast<int>(std::round(seconds * 1000)), 80, 1000);
    }
    int axisDurationMilliseconds(double axisError, double rate) const {
        // Probe an unmeasured mechanical axis by <=9 arcsec, then use <=36
        // arcsec bursts. Never let a low measured gain increase that physical
        // command envelope. Guide pulses handle the final few arcseconds.
        const double travel = calibrated
            ? std::min(std::abs(axisError) * .75 / rateScale, .010)
            : std::min(std::abs(axisError) * .5, .0025);
        return std::clamp(static_cast<int>(std::round(travel / rate * 1000)), 50, calibrated ? 1000 : 200);
    }
};

template<class Rates>
double mosaicSupportedAxisRate(const Rates& ranges) {
    constexpr double maximum = 8.0 * 360.0 / 86164.0905;
    double result = 0;
    for (const auto& range : ranges) {
        if (!std::isfinite(range.minimum) || !std::isfinite(range.maximum) ||
            range.minimum < 0 || range.maximum < range.minimum || range.minimum > maximum) continue;
        result = std::max(result, std::min(range.maximum, maximum));
    }
    // Near-sidereal RA axis rates can nearly cancel sky motion; don't select
    // an ambiguous / unhelpful slow axis range in place of normal guiding.
    return result >= 3.0 * 360.0 / 86164.0905 ? result : 0;
}
inline bool mosaicMayUseAxisMotion(int alignment, bool tracking, double rate, double error) {
    return (alignment == 1 || alignment == 2) && tracking && std::isfinite(rate) &&
        rate > 0 && rate <= 8.0 * 360.0 / 86164.0905 && std::abs(error) > 14.0 / 3600.0;
}
}
