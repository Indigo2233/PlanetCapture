#include "mosaic_pulse_axis.hpp"
#include "lunar_reference_metadata.hpp"
#include "bounded_axis_motion.hpp"
#include <QCoreApplication>
#include <QJsonObject>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <atomic>
#include <future>
#include <limits>
#include <vector>

using namespace planetcapture::ui;
namespace {
void require(bool value, const char* error) { if (!value) throw std::runtime_error(error); }
void tests() {
    const QString low = "http://svs.gsfc.nasa.gov/vis/a000000/a005500/a005587/frames/730x730_1x1_30p/moon.7045.jpg";
    const QString high = "http://svs.gsfc.nasa.gov/vis/a000000/a005500/a005587/frames/5760x3240_16x9_30p/fancy/comp.7045.tif";
    const auto image = nasaLunarImageUrl({{"image", QJsonObject{{"url", low}}}, {"image_highres", QJsonObject{{"url", high}}}});
    require(image.scheme() == "https" && image.path().contains("/plain/moon.7045.tif"), "real NASA 2026 http response upgrades to secure plain high-resolution image");
    require(nasaLunarImageUrl({{"image", QJsonObject{{"url", low}}}}).scheme() == "https", "low-resolution URL fallback upgrades to TLS too");
    for (const auto& url : {"https://evil.example/vis/moon.jpg", "file:///vis/moon.jpg", "https://svs.gsfc.nasa.gov.evil.example/vis/x.tif", "https://user:password@svs.gsfc.nasa.gov/vis/x.tif", "https://svs.gsfc.nasa.gov:8080/vis/x.tif"})
        require(nasaLunarImageUrl({{"image", QJsonObject{{"url", url}}}}).isEmpty(), "NASA reference whitelist must not widen");
    require(nasaLunarImageUrl({}).isEmpty(), "missing image must not resolve to NASA homepage");
    for (int physicalPolarity : {-1, 1}) {
        for (double target : {-.04, -.006, .006, .04}) {
            MosaicPulseAxis axis;
            double coordinate = 0;
            int pulses = 0;
            while (std::abs(target - coordinate) > 3.0 / 3600.0 && ++pulses < 64) {
                const double error = target - coordinate;
                const int sign = axis.directionSign(error);
                const int duration = axis.durationMilliseconds(error, .002089);
                require(duration >= 80 && duration <= 1000, "pulse is always bounded to one second");
                const double expected = .002089 * duration / 1000.;
                double next = coordinate + physicalPolarity * sign * expected;
                next = std::round(next * 7200.) / 7200.; // half-arcsecond encoder resolution
                require(axis.observe(next - coordinate, sign, expected) != MosaicPulseAxis::Observation::Unsafe,
                        "measured polarity is learned and tolerated, not mistaken for unsafe motion");
                coordinate = next;
            }
            require(pulses < 64 && std::abs(target - coordinate) <= 3.0 / 3600.0, "converge with either driver polarity and quantized coordinates");
            require(axis.polarity == physicalPolarity, "correct polarity retained for subsequent mosaic moves");
        }
    }
    MosaicPulseAxis jitter;
    require(jitter.observe(-.2 / 3600., 1, 7.5 / 3600.) == MosaicPulseAxis::Observation::Unresolved && !jitter.calibrated,
            "readout jitter does not reverse direction");
    require(jitter.observe(.3, 1, .002) == MosaicPulseAxis::Observation::Unsafe,
            "large actual jump still stops instead of loosening safety guards");
    MosaicPulseAxis changed;
    require(changed.observe(.002, 1, .002) == MosaicPulseAxis::Observation::Calibrated, "normal initial calibration");
    require(changed.observe(-.002, 1, .002) == MosaicPulseAxis::Observation::Unsafe,
            "polarity changing after calibration stops, not repeated auto reversal");
}
void boundedAxisTests() {
    using namespace std::chrono;
    std::atomic_bool motorOn{}, cancel{};
    std::atomic_int stoppedAfter{};
    const auto start = steady_clock::now();
    auto future = std::async(std::launch::async, [&] {
        return runBoundedAxisMotion(.03, 100, [&](double rate) {
            motorOn = rate != 0;
            if (rate == 0) stoppedAfter = static_cast<int>(duration_cast<milliseconds>(steady_clock::now() - start).count());
            return true;
        }, [&] { return cancel.load(); });
    });
    std::this_thread::sleep_for(milliseconds(600)); // Deliberately do not pump a GUI event loop.
    require(!motorOn && stoppedAfter > 50 && stoppedAfter < 400 && future.get().success(),
            "axis stopping must not wait for the GUI to become responsive");
    int stops = 0;
    const auto thrown = runBoundedAxisMotion(.02, 100, [&](double rate) {
        if (rate != 0) throw std::runtime_error("driver start failure after possible motion");
        ++stops; return true;
    }, [] { return false; });
    require(!thrown.success() && thrown.stopped && stops == 1, "zero rate required even after start exception");
    const auto failed = runBoundedAxisMotion(.02, 100, [&](double rate) { if (rate == 0) ++stops; return false; }, [] { return false; });
    require(!failed.success() && !failed.stopped && stops == 2, "failed stop must never count as successful arrival");
    const auto slowStart = steady_clock::now();
    const auto delayed = runBoundedAxisMotion(.02, 100, [](double rate) {
        if (rate != 0) std::this_thread::sleep_for(milliseconds(80)); return true;
    }, [] { return false; });
    require(delayed.success() && duration_cast<milliseconds>(steady_clock::now() - slowStart).count() < 165,
            "start RPC latency must count inside duration budget");
    cancel = false;
    auto cancelled = std::async(std::launch::async, [&] {
        return runBoundedAxisMotion(.02, 900, [&](double rate) { motorOn = rate != 0; return true; }, [&] { return cancel.load(); });
    });
    std::this_thread::sleep_for(milliseconds(60)); cancel = true;
    require(cancelled.get().cancelled && !motorOn, "cancelled movement did not stop");
    struct Range { double minimum{}, maximum{}; };
    constexpr double axisRate = 8.0 * 360.0 / 86164.0905;
    require(std::abs(mosaicSupportedAxisRate(std::vector<Range>{{0, 5}}) - axisRate) < 1e-10, "axis rate not capped to 8x");
    require(mosaicSupportedAxisRate(std::vector<Range>{{.1, 5}}) == 0, "must not round up to unsupported dangerous minimum");
    require(mosaicSupportedAxisRate(std::vector<Range>{{0, .004}, {1, .1}, {0, std::numeric_limits<double>::quiet_NaN()}}) == 0,
            "invalid / near-sidereal rate ranges must fall back to guiding");
    require(!mosaicMayUseAxisMotion(0, true, axisRate, .02) && !mosaicMayUseAxisMotion(-1, true, axisRate, .02) &&
            !mosaicMayUseAxisMotion(2, false, axisRate, .02) && !mosaicMayUseAxisMotion(2, true, axisRate, .001),
            "altaz / unknown alignment / stopped tracking / fine approach must not use mechanical axis move");

    for (int guidePolarity : {-1, 1}) for (int mechanicalPolarity : {-1, 1}) for (double target : {-.05, -.015, .015, .05}) {
        const auto simulate = [&](bool fast) {
            MosaicPulseAxis guide, mechanical;
            double coordinate = 0, seconds = 0;
            for (int count = 0; count < 64; ++count) {
                const double error = target - coordinate;
                if (std::abs(error) <= 3.0 / 3600.0) return seconds;
                const bool coarse = fast && mosaicMayUseAxisMotion(2, true, axisRate, error);
                auto& model = coarse ? mechanical : guide;
                const double rate = coarse ? axisRate : .002089037;
                const int duration = coarse ? model.axisDurationMilliseconds(error, rate) : model.durationMilliseconds(error, rate);
                require(!coarse || rate * duration / 1000.0 <= (model.calibrated ? .01002 : .00252), "coarse burst exceeds physical travel envelope");
                const int sign = model.directionSign(error);
                const double expected = rate * duration / 1000.0;
                const double actual = coarse
                    ? mechanicalPolarity * sign * rate * std::max(0.0, duration / 1000.0 - .025) + .004178 * duration / 1000.0
                    : guidePolarity * sign * expected;
                const double next = std::round((coordinate + actual) * 7200.0) / 7200.0;
                require(model.observe(next - coordinate, sign, expected) != MosaicPulseAxis::Observation::Unsafe, "coarse/fine polarity and tracking-offset model failed");
                coordinate = next; seconds += duration / 1000.0 + (coarse ? .18 : .45);
            }
            throw std::runtime_error("coarse/fine approach did not converge within 64 commands");
        };
        const double baseline = simulate(false), improved = simulate(true);
        require(improved < baseline * .6, "simulated movement did not improve significantly over 0.5x guide-only motion");
        std::printf("SIM target_arcsec=%.1f guide_sign=%d axis_sign=%d guide_seconds=%.3f fast_seconds=%.3f\n", target * 3600, guidePolarity, mechanicalPolarity, baseline, improved);
    }
}
}
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try { tests(); boundedAxisTests(); std::puts("PASS: NASA URLs, bounded worker axis stopping, safe rates, independent direction calibration, coarse/fine speed and convergence"); return 0; }
    catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
