#include "planetcapture/automation/autofocus.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace planetcapture {

AutofocusResult solveAutofocus(
    const std::vector<FocusSample>& samples, FocusMetricGoal goal)
{
    AutofocusResult result;
    if (samples.size() < 5) {
        result.message = "Autofocus requires at least five samples";
        return result;
    }
    long double sx{}, sx2{}, sx3{}, sx4{}, sy{}, sxy{}, sx2y{};
    const long double sign = goal == FocusMetricGoal::Maximize ? 1.0L : -1.0L;
    long double center = 0.0L;
    for (const auto& sample : samples) center += sample.position;
    center /= samples.size();
    long double scale = 0.0L;
    for (const auto& sample : samples)
        scale = std::max(scale, std::abs(static_cast<long double>(sample.position) - center));
    if (scale < 1.0L) {
        result.message = "Autofocus samples do not span distinct positions";
        return result;
    }
    for (const auto& sample : samples) {
        if (!std::isfinite(sample.metric)) {
            result.message = "Autofocus metric is not finite";
            return result;
        }
        const long double x = (sample.position - center) / scale;
        const long double y = sign * sample.metric;
        const long double x2 = x * x;
        sx += x; sx2 += x2; sx3 += x2 * x; sx4 += x2 * x2;
        sy += y; sxy += x * y; sx2y += x2 * y;
    }
    long double matrix[3][4] = {
        {sx4, sx3, sx2, sx2y},
        {sx3, sx2, sx, sxy},
        {sx2, sx, static_cast<long double>(samples.size()), sy}};
    for (int column = 0; column < 3; ++column) {
        int pivot = column;
        for (int row = column + 1; row < 3; ++row) {
            if (std::abs(matrix[row][column]) > std::abs(matrix[pivot][column])) pivot = row;
        }
        if (std::abs(matrix[pivot][column]) < 1e-18L) {
            result.message = "Autofocus samples do not span a usable curve";
            return result;
        }
        if (pivot != column) {
            for (int cell = column; cell < 4; ++cell) {
                std::swap(matrix[pivot][cell], matrix[column][cell]);
            }
        }
        const auto divisor = matrix[column][column];
        for (int cell = column; cell < 4; ++cell) matrix[column][cell] /= divisor;
        for (int row = 0; row < 3; ++row) {
            if (row == column) continue;
            const auto factor = matrix[row][column];
            for (int cell = column; cell < 4; ++cell) {
                matrix[row][cell] -= factor * matrix[column][cell];
            }
        }
    }
    const long double a = matrix[0][3];
    const long double b = matrix[1][3];
    const long double c = matrix[2][3];
    if (!(a < -1e-12L)) {
        result.message = "Autofocus curve has no usable optimum";
        return result;
    }
    const long double normalizedOptimum = -b / (2.0L * a);
    const long double optimum = center + normalizedOptimum * scale;
    const auto [minimum, maximum] = std::minmax_element(
        samples.begin(), samples.end(), [](const auto& left, const auto& right) {
            return left.position < right.position;
        });
    if (!(optimum > minimum->position && optimum < maximum->position)) {
        result.message = "Autofocus optimum is outside the sampled interval";
        return result;
    }
    const long double mean = sy / samples.size();
    long double residual{}, total{};
    for (const auto& sample : samples) {
        const long double x = (sample.position - center) / scale;
        const long double y = sign * sample.metric;
        const long double fitted = a * x * x + b * x + c;
        residual += (y - fitted) * (y - fitted);
        total += (y - mean) * (y - mean);
    }
    result.valid = true;
    result.bestPosition = static_cast<std::int32_t>(std::llround(optimum));
    result.fittedMetric = static_cast<double>(sign *
        (a * normalizedOptimum * normalizedOptimum + b * normalizedOptimum + c));
    result.curveA = static_cast<double>(sign * a / (scale * scale));
    result.curveB = static_cast<double>(sign * (b / scale - 2.0L * a * center / (scale * scale)));
    result.curveC = static_cast<double>(sign *
        (c - b * center / scale + a * center * center / (scale * scale)));
    result.confidence = total <= 1e-18L ? 1.0 :
        std::clamp(1.0 - static_cast<double>(residual / total), 0.0, 1.0);
    result.message = "Autofocus optimum fitted";
    if (samples.size() >= 7 && residual > 1e-12L) {
        // A hyperbola often follows star-width measurements farther from
        // focus better than a parabola.  For every candidate center/width,
        // solve baseline and slope by linear least squares, then require a
        // substantial residual improvement before selecting the extra model.
        const long double low = (minimum->position - center) / scale;
        const long double high = (maximum->position - center) / scale;
        long double bestResidual = residual;
        long double bestCenter{}, bestWidth{}, bestBaseline{}, bestSlope{};
        for (int centerIndex = 10; centerIndex <= 190; ++centerIndex) {
            const long double candidateCenter =
                low + (high - low) * centerIndex / 200.0L;
            for (int widthIndex = 1; widthIndex <= 64; ++widthIndex) {
                const long double width = widthIndex / 80.0L;
                long double sh{}, sh2{}, shy{};
                for (const auto& sample : samples) {
                    const long double x = (sample.position - center) / scale;
                    const long double h = std::hypot(x - candidateCenter, width);
                    sh += h;
                    sh2 += h * h;
                    shy += h * sign * sample.metric;
                }
                const long double denominator = samples.size() * sh2 - sh * sh;
                if (denominator <= 1e-18L) continue;
                const long double slope =
                    (samples.size() * shy - sh * sy) / denominator;
                if (slope >= 0.0L) continue;
                const long double baseline = (sy - slope * sh) / samples.size();
                long double squaredError{};
                for (const auto& sample : samples) {
                    const long double x = (sample.position - center) / scale;
                    const long double fitted = baseline + slope *
                        std::hypot(x - candidateCenter, width);
                    const long double error = sign * sample.metric - fitted;
                    squaredError += error * error;
                }
                if (squaredError < bestResidual) {
                    bestResidual = squaredError;
                    bestCenter = candidateCenter;
                    bestWidth = width;
                    bestBaseline = baseline;
                    bestSlope = slope;
                }
            }
        }
        if (bestResidual < residual * 0.8L) {
            const long double hyperCenter = center + bestCenter * scale;
            result.model = FocusCurveModel::Hyperbola;
            result.bestPosition = static_cast<std::int32_t>(std::llround(hyperCenter));
            result.hyperbolaCenter = static_cast<double>(hyperCenter);
            result.hyperbolaWidth = static_cast<double>(bestWidth * scale);
            result.hyperbolaBaseline = static_cast<double>(sign * bestBaseline);
            result.hyperbolaAmplitude = static_cast<double>(sign * bestSlope / scale);
            result.fittedMetric = result.hyperbolaBaseline +
                result.hyperbolaAmplitude * result.hyperbolaWidth;
            result.confidence = total <= 1e-18L ? 1.0 :
                std::clamp(1.0 - static_cast<double>(bestResidual / total), 0.0, 1.0);
            result.message = "Autofocus hyperbolic optimum fitted";
        }
    }
    return result;
}

AdaptiveFocusDecision planAdaptiveFocus(
    const std::vector<FocusSample>& samples, std::int32_t startPosition,
    std::int32_t step, FocusMetricGoal goal, std::int32_t maximumPosition)
{
    AdaptiveFocusDecision decision;
    constexpr std::size_t safetyMaximumMeasurements = 25;
    constexpr std::int64_t safetyMaximumTravelSteps = 16;
    if (step <= 0 || startPosition < 0 || maximumPosition < startPosition) {
        decision.finished = true;
        decision.message = "Invalid focuser scan bounds";
        return decision;
    }
    const std::int64_t lower = std::max<std::int64_t>(
        0, static_cast<std::int64_t>(startPosition) - safetyMaximumTravelSteps * step);
    const std::int64_t upper = std::min<std::int64_t>(
        maximumPosition,
        static_cast<std::int64_t>(startPosition) + safetyMaximumTravelSteps * step);
    std::set<std::int32_t> seen;
    for (const auto& sample : samples) {
        if (!std::isfinite(sample.metric) || !std::isfinite(sample.uncertainty) ||
            sample.uncertainty < 0.0 ||
            (static_cast<std::int64_t>(sample.position) - startPosition) % step != 0 ||
            !seen.insert(sample.position).second) {
            decision.finished = true;
            decision.message = "Invalid or repeated focus measurement";
            return decision;
        }
    }
    const auto offer = [&](std::int64_t proposed) {
        if (samples.size() >= safetyMaximumMeasurements ||
            proposed < lower || proposed > upper || seen.contains(
                static_cast<std::int32_t>(proposed))) return false;
        decision.nextPosition = static_cast<std::int32_t>(proposed);
        return true;
    };
    if (samples.empty()) {
        offer(startPosition);
        return decision;
    }
    if (samples.size() == 1) {
        if (offer(static_cast<std::int64_t>(startPosition) + step) ||
            offer(static_cast<std::int64_t>(startPosition) - step)) return decision;
        decision.finished = true;
        decision.message = "No travel available around the starting position";
        return decision;
    }
    if (samples.size() == 2 &&
        offer(static_cast<std::int64_t>(startPosition) - step)) return decision;

    auto ordered = samples;
    std::ranges::sort(ordered, {}, &FocusSample::position);
    const auto better = [goal](const FocusSample& left, const FocusSample& right) {
        return goal == FocusMetricGoal::Maximize
            ? left.metric > right.metric : left.metric < right.metric;
    };
    auto best = ordered.begin();
    for (auto it = ordered.begin() + 1; it != ordered.end(); ++it)
        if (better(*it, *best)) best = it;
    const auto leftCount = static_cast<std::size_t>(best - ordered.begin());
    const auto rightCount = ordered.size() - leftCount - 1;
    constexpr std::size_t minimumShoulderPoints = 4;
    if (leftCount >= minimumShoulderPoints &&
        rightCount >= minimumShoulderPoints) {
        const auto improvement = [goal, best](const FocusSample& shoulder) {
            return goal == FocusMetricGoal::Maximize
                ? best->metric - shoulder.metric : shoulder.metric - best->metric;
        };
        const auto leftProminence = improvement(*(best - minimumShoulderPoints));
        const auto rightProminence = improvement(*(best + minimumShoulderPoints));
        double scatter = best->uncertainty;
        for (const auto& sample : ordered)
            scatter = std::max(scatter, sample.uncertainty);
        // A high R² alone cannot establish a real peak in an almost flat,
        // noisy curve. The shoulders must clear both a relative and measured
        // frame-noise threshold before any fitted position is accepted.
        const double prominenceFloor = std::max(
            std::abs(best->metric) * 0.04, scatter * 4.0);
        if (leftProminence > prominenceFloor &&
            rightProminence > prominenceFloor) {
            const auto localFirst = best - minimumShoulderPoints;
            const auto localLast = best + minimumShoulderPoints + 1;
            const std::vector<FocusSample> local(localFirst, localLast);
            decision.fit = solveAutofocus(local, goal);
        }
        if (decision.fit.valid && decision.fit.confidence >= 0.85 &&
            std::abs(static_cast<std::int64_t>(decision.fit.bestPosition) -
                     best->position) <= static_cast<std::int64_t>(step) * 2) {
            decision.finished = true;
            decision.success = true;
            decision.message = "Extremum confirmed by four full-step samples on both sides";
            return decision;
        }
        // Once both shoulders are present, more sub-step points only add
        // correlated noise and motor reversals. Stop safely instead.
        decision.finished = true;
        decision.message = "Curve is flat or noisy; increase scan step or improve image stability";
        return decision;
    }
    if (leftCount < minimumShoulderPoints &&
        offer(static_cast<std::int64_t>(ordered.front().position) - step))
        return decision;
    if (rightCount < minimumShoulderPoints &&
        offer(static_cast<std::int64_t>(ordered.back().position) + step))
        return decision;
    decision.finished = true;
    decision.message = samples.size() >= safetyMaximumMeasurements
        ? "Adaptive scan reached its safety measurement limit"
        : "No reliable bracketed extremum within focuser safety travel";
    return decision;
}

std::int32_t compensatedFocusPosition(
    std::int32_t referencePosition, double referenceTemperature,
    double currentTemperature, double stepsPerDegree, std::int32_t filterOffset)
{
    if (!std::isfinite(referenceTemperature) || !std::isfinite(currentTemperature) ||
        !std::isfinite(stepsPerDegree)) return referencePosition + filterOffset;
    const auto correction = std::llround(
        (currentTemperature - referenceTemperature) * stepsPerDegree);
    const auto value = static_cast<long long>(referencePosition) + correction + filterOffset;
    return static_cast<std::int32_t>(std::clamp<long long>(
        value, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
}

bool focusVerificationAcceptable(const FocusSample& bestObserved,
                                 double measuredAtFit, FocusMetricGoal goal)
{
    if (!std::isfinite(bestObserved.metric) ||
        !std::isfinite(bestObserved.uncertainty) ||
        !std::isfinite(measuredAtFit) || measuredAtFit <= 0.0)
        return false;
    const double degradation = goal == FocusMetricGoal::Maximize
        ? bestObserved.metric - measuredAtFit
        : measuredAtFit - bestObserved.metric;
    return degradation <= std::max(
        std::abs(bestObserved.metric) * 0.05,
        bestObserved.uncertainty * 4.0);
}

} // namespace planetcapture
