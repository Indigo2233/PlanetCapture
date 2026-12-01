#pragma once

#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace planetcapture {

enum class FocusMetricGoal { Maximize, Minimize };
enum class FocusCurveModel { Parabola, Hyperbola };

struct FocusSample {
    std::int32_t position{};
    double metric{};
    // Robust frame-to-frame scatter at this position (median absolute deviation).
    double uncertainty{};
};

struct AutofocusResult {
    bool valid{false};
    std::int32_t bestPosition{};
    double fittedMetric{};
    double confidence{};
    // Coefficients of the fitted metric curve in the original metric's
    // coordinate system: metric = a*x*x + b*x + c.  Keeping these alongside
    // the optimum lets the UI render the same fit that made the decision.
    double curveA{};
    double curveB{};
    double curveC{};
    FocusCurveModel model{FocusCurveModel::Parabola};
    // metric = baseline + amplitude * hypot(position - center, width).
    double hyperbolaBaseline{};
    double hyperbolaAmplitude{};
    double hyperbolaCenter{};
    double hyperbolaWidth{};
    std::string message;
};

// A scan has no user-selected sample count.  It expands until the measured
// optimum has support on both sides, then accepts only a well-bracketed fit.
// maxTravelSteps/maxMeasurements are independent hardware safety ceilings.
struct AdaptiveFocusDecision {
    bool finished{false};
    bool success{false};
    std::int32_t nextPosition{};
    AutofocusResult fit;
    std::string message;
};

[[nodiscard]] AdaptiveFocusDecision planAdaptiveFocus(
    const std::vector<FocusSample>& samples, std::int32_t startPosition,
    std::int32_t step, FocusMetricGoal goal,
    std::int32_t maximumPosition = std::numeric_limits<std::int32_t>::max());

[[nodiscard]] AutofocusResult solveAutofocus(
    const std::vector<FocusSample>& samples,
    FocusMetricGoal goal = FocusMetricGoal::Maximize);

[[nodiscard]] bool focusVerificationAcceptable(
    const FocusSample& bestObserved, double measuredAtFit,
    FocusMetricGoal goal);

[[nodiscard]] std::int32_t compensatedFocusPosition(
    std::int32_t referencePosition, double referenceTemperature,
    double currentTemperature, double stepsPerDegree,
    std::int32_t filterOffset = 0);

} // namespace planetcapture
