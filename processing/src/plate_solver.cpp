#include "planetcapture/processing/plate_solver.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace planetcapture {
namespace {

constexpr double kDegreesPerRadian = 180.0 / std::numbers::pi;
constexpr double kArcsecondsPerRadian = 206264.80624709636;

std::string number(double value)
{
    std::ostringstream stream;
    stream.precision(15);
    stream << value;
    return stream.str();
}

std::string trim(std::string_view value)
{
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return std::string(value.substr(first, last - first + 1));
}

std::string upper(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return value;
}

std::optional<double> toDouble(std::string_view text)
{
    auto value = trim(text);
    if (value.empty()) return {};
    char* end = nullptr;
    const auto parsed = std::strtod(value.c_str(), &end);
    if (end == value.c_str() || !std::isfinite(parsed)) return {};
    while (*end != '\0' && std::isspace(static_cast<unsigned char>(*end))) ++end;
    if (*end != '\0' && *end != '/' && *end != '#' && *end != ';') return {};
    return parsed;
}

int safeMatchedStarCount(double value)
{
    if (!std::isfinite(value) || value < 0.0 ||
        value > static_cast<double>(std::numeric_limits<int>::max())) return 0;
    return static_cast<int>(std::llround(value));
}

bool validPlateSolution(const PlateSolveResult& result)
{
    return result.success &&
           std::isfinite(result.rightAscensionHours) &&
           result.rightAscensionHours >= 0.0 &&
           result.rightAscensionHours < 24.0 &&
           std::isfinite(result.declinationDegrees) &&
           result.declinationDegrees >= -90.0 &&
           result.declinationDegrees <= 90.0 &&
           std::isfinite(result.pixelScaleArcseconds) &&
           result.pixelScaleArcseconds > 0.0 &&
           std::isfinite(result.rotationDegrees);
}

std::vector<double> numbers(std::string_view text)
{
    std::string normalized(text);
    std::replace(normalized.begin(), normalized.end(), ',', ' ');
    std::replace(normalized.begin(), normalized.end(), ';', ' ');
    std::istringstream stream(normalized);
    std::vector<double> result;
    double value = 0;
    while (stream >> value) result.push_back(value);
    return result;
}

std::unordered_map<std::string, std::string> keyValues(std::string_view text)
{
    std::unordered_map<std::string, std::string> result;
    std::istringstream stream{std::string(text)};
    std::string line;
    while (std::getline(stream, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        auto separator = line.find('=');
        if (separator == std::string::npos) separator = line.find(':');
        if (separator == std::string::npos) continue;
        result[upper(trim(std::string_view(line).substr(0, separator)))] =
            trim(std::string_view(line).substr(separator + 1));
    }
    return result;
}

bool truthy(std::string_view value)
{
    const auto normalized = upper(trim(value));
    return normalized == "T" || normalized == "TRUE" || normalized == "1" || normalized == "YES";
}

} // namespace

std::string plateSolverName(PlateSolverKind kind)
{
    if (kind == PlateSolverKind::Sparse) return "PlanetCapture Sparse";
    return kind == PlateSolverKind::Astap ? "ASTAP" : "PlateSolve3";
}

int recommendAstapRetryDownsample(int currentDownsample,
                                  std::string_view diagnostics,
                                  int maximumDownsample) noexcept
{
    const int maximum = std::max(1, maximumDownsample);
    const int current = std::clamp(currentDownsample, 1, maximum);
    auto message = std::string(diagnostics);
    std::transform(message.begin(), message.end(), message.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    const auto contains = [&message](std::string_view text) {
        return message.find(text) != std::string::npos;
    };

    // "Remaining image dimensions too low" means the binned image has become
    // too small, whereas ASTAP's "not enough stars / increase downsampling"
    // means binning is needed to make weak stars detectable.  They are
    // opposite conditions and must not be grouped merely because both mention
    // downsampling.  Explicit instructions take priority over generic errors.
    const bool mustReduce =
        contains("remaining image dimensions too low") ||
        contains("reduce or remove downsampling") ||
        contains("reduce downsampling");
    if (mustReduce && current > 1) return current - 1;

    const bool mustIncrease =
        contains("increase downsampling") ||
        contains("not enough stars") || contains("too few stars") ||
        contains("insufficient stars") ||
        (contains("only ") && contains(" stars found")) ||
        contains("too many stars") || contains("excessive number of stars") ||
        contains("out of memory");
    if (mustIncrease && current < maximum) return current + 1;
    return current;
}

PlateSolverProcess buildPlateSolverProcess(PlateSolverKind kind,
                                            const std::filesystem::path& executable,
                                            const PlateSolveRequest& request)
{
    if (request.imagePath.empty()) throw std::invalid_argument("Plate solve image path is empty");
    PlateSolverProcess process;
    process.executable = executable;
    process.resultPath = request.imagePath;
    const auto utf8Path = [](const std::filesystem::path& path) {
        const auto bytes = path.u8string();
        return std::string(bytes.begin(), bytes.end());
    };
    if (kind == PlateSolverKind::Sparse) {
        if (!request.hintRightAscensionHours || !request.hintDeclinationDegrees ||
            request.pixelScaleArcseconds <= 0)
            throw std::invalid_argument("Sparse solver requires a pointing hint and pixel scale");
        process.resultPath.replace_extension(".sparse.ini");
        process.arguments = {"--image", utf8Path(request.imagePath), "--output", utf8Path(process.resultPath),
                             "--ra-hours", number(*request.hintRightAscensionHours), "--dec", number(*request.hintDeclinationDegrees),
                             "--scale", number(request.pixelScaleArcseconds), "--radius", number(request.searchRadiusDegrees)};
        if (!request.catalogDirectory.empty()) {
            process.arguments.insert(process.arguments.end(), {"--catalog", utf8Path(request.catalogDirectory)});
        }
        return process;
    }
    if (kind == PlateSolverKind::Astap) {
        process.resultPath.replace_extension(".ini");
    } else {
        // PlateSolve3 writes <image stem>_PS3.txt next to the source image.
        // Looking for <image stem>.txt makes a successful solve appear to fail.
        auto resultName = request.imagePath.stem();
        resultName += "_PS3.txt";
        process.resultPath = request.imagePath.parent_path() / resultName;
    }
    if (kind == PlateSolverKind::Astap) {
        process.arguments = {"-f", utf8Path(request.imagePath), "-r", number(std::max(0.1, request.searchRadiusDegrees)),
                             "-s", std::to_string(std::max(20, request.maximumStars))};
        if (!request.catalogDirectory.empty())
            process.arguments.insert(process.arguments.end(), {"-d", utf8Path(request.catalogDirectory)});
        if (request.fieldHeightDegrees > 0) {
            process.arguments.insert(process.arguments.end(), {"-fov", number(request.fieldHeightDegrees)});
        }
        if (!request.blind && request.hintRightAscensionHours && request.hintDeclinationDegrees) {
            process.arguments.insert(process.arguments.end(), {"-ra", number(*request.hintRightAscensionHours),
                "-spd", number(*request.hintDeclinationDegrees + 90.0)});
        }
        process.arguments.insert(process.arguments.end(), {"-z", std::to_string(std::max(0, request.downsample))});
        process.arguments.insert(process.arguments.end(), {"-wcs", "-log"});
    } else {
        if (!request.hintRightAscensionHours || !request.hintDeclinationDegrees ||
            request.fieldWidthDegrees <= 0 || request.fieldHeightDegrees <= 0) {
            throw std::invalid_argument("PlateSolve3 requires RA/Dec and field-of-view hints");
        }
        process.arguments = {utf8Path(request.imagePath),
            number(*request.hintRightAscensionHours * 15.0 / kDegreesPerRadian),
            number(*request.hintDeclinationDegrees / kDegreesPerRadian),
            number(request.fieldWidthDegrees / kDegreesPerRadian),
            number(request.fieldHeightDegrees / kDegreesPerRadian)};
    }
    return process;
}

PlateSolveResult parseAstapResult(std::string_view text)
{
    PlateSolveResult result;
    const auto values = keyValues(text);
    const auto solved = values.find("PLTSOLVD");
    result.success = solved != values.end() && truthy(solved->second);
    const auto read = [&values](const char* key) -> std::optional<double> {
        const auto found = values.find(key);
        return found == values.end() ? std::optional<double>{} : toDouble(found->second);
    };
    const auto rightAscensionDegrees = read("CRVAL1");
    const auto declinationDegrees = read("CRVAL2");
    if (rightAscensionDegrees) {
        result.rightAscensionHours = std::fmod(*rightAscensionDegrees / 15.0, 24.0);
        if (result.rightAscensionHours < 0.0)
            result.rightAscensionHours += 24.0;
    }
    if (declinationDegrees) result.declinationDegrees = *declinationDegrees;
    if (const auto crota2 = read("CROTA2")) result.rotationDegrees = *crota2;
    else if (const auto crota1 = read("CROTA1")) result.rotationDegrees = *crota1;
    else if (const auto crota = read("CROTA")) result.rotationDegrees = *crota;
    if (const auto scaleX = read("CDELT1"))
        result.pixelScaleArcseconds = std::abs(*scaleX) * 3600.0;
    else if (const auto scaleY = read("CDELT2"))
        result.pixelScaleArcseconds = std::abs(*scaleY) * 3600.0;
    if (const auto matched = read("PLTSOLVDN"))
        result.matchedStars = safeMatchedStarCount(*matched);
    const auto cd11 = read("CD1_1"), cd12 = read("CD1_2"), cd21 = read("CD2_1"), cd22 = read("CD2_2");
    if (cd11 && cd12 && cd21 && cd22) {
        const double determinant = *cd11 * *cd22 - *cd12 * *cd21;
        // In preview coordinates the ordinary north-up/east-left transform has
        // a positive determinant. A negative determinant is the additional
        // east/west reflection represented by PreviewWidget::bodyMirrored.
        // CROTA can differ by 180 degrees depending on the CDELT convention;
        // the signed CD first column retains the physical camera orientation
        // and therefore distinguishes the two sides of a meridian flip.
        result.mirrored = determinant < 0;
        result.rotationDegrees = result.mirrored
            ? std::atan2(-*cd21, *cd11) * kDegreesPerRadian
            : std::atan2(*cd21, -*cd11) * kDegreesPerRadian;
        if (result.pixelScaleArcseconds <= 0.0) {
            result.pixelScaleArcseconds =
                std::hypot(*cd11, *cd21) * 3600.0;
        }
    }
    if (const auto warning = values.find("WARNING"); warning != values.end()) result.warning = warning->second;
    if (const auto error = values.find("ERROR"); error != values.end()) result.error = error->second;
    if (result.success &&
        (!rightAscensionDegrees || !declinationDegrees ||
         !validPlateSolution(result))) {
        result.success = false;
        result.error = "ASTAP returned an incomplete or invalid WCS solution";
    } else if (!result.success && result.error.empty()) {
        result.error = "ASTAP did not find a solution";
    }
    result.method = "ASTAP";
    return result;
}

PlateSolveResult parsePlateSolve3Result(std::string_view text)
{
    PlateSolveResult result;
    result.method = "PlateSolve3";
    const auto values = keyValues(text);
    if (const auto found = values.find("PLATESOLVE_WAS_SUCCESSFUL"); found != values.end())
        result.success = truthy(found->second);
    std::vector<std::string> lines;
    std::istringstream stream{std::string(text)};
    for (std::string line; std::getline(stream, line);) if (!(line = trim(line)).empty()) lines.push_back(line);
    if (!result.success && !lines.empty()) result.success = truthy(lines.front());

    const auto findPair = [&values, &lines](const char* key, std::size_t fallbackLine) {
        if (const auto found = values.find(key); found != values.end()) return numbers(found->second);
        if (lines.size() > fallbackLine) return numbers(lines[fallbackLine]);
        return std::vector<double>{};
    };
    const auto center = findPair("RA,DEC", 1);
    const bool hasCenter = center.size() >= 2 &&
                           std::isfinite(center[0]) &&
                           std::isfinite(center[1]);
    if (hasCenter) {
        result.rightAscensionHours = std::fmod(
            center[0] * kDegreesPerRadian / 15.0, 24.0);
        if (result.rightAscensionHours < 0.0)
            result.rightAscensionHours += 24.0;
        result.declinationDegrees = center[1] * kDegreesPerRadian;
    }
    const auto scaleRotation = findPair("IMSCALE,ROT", 2);
    if (scaleRotation.size() >= 2) {
        if (scaleRotation[0] > 0) result.pixelScaleArcseconds = kArcsecondsPerRadian / scaleRotation[0];
        result.rotationDegrees = scaleRotation[1];
    }
    const auto match = values.find("MATCH_METHOD");
    if (match != values.end()) result.method = "PlateSolve3 · " + match->second;
    else if (lines.size() > 3 && numbers(lines[3]).empty())
        result.method = "PlateSolve3 · " + lines[3];
    const auto affine = findPair("A,B,C,D,ALPHA,BETA,THETA,GAMMA", 4);
    if (affine.size() >= 4 && std::ranges::all_of(
            affine.begin(), affine.begin() + 4,
            [](double value) { return std::isfinite(value); })) {
        const double determinant = affine[0] * affine[3] -
                                   affine[1] * affine[2];
        if (std::isfinite(determinant) && std::abs(determinant) > 1.0e-18)
            result.mirrored = determinant < 0.0;
    }
    auto summary = findPair("MAGOFFSET,WRMS,AVEBG,NUMPLATE,NUMMATCHED", 7);
    if (summary.size() < 5) {
        // Native PlateSolve3 output has no keys and currently places this five-value
        // summary on line 7 (zero-based line 6). Scan from the end so minor version
        // changes and optional lines do not silently lose the matched-star count.
        for (auto line = lines.rbegin(); line != lines.rend(); ++line) {
            auto candidate = numbers(*line);
            if (candidate.size() == 5) {
                summary = std::move(candidate);
                break;
            }
        }
    }
    if (summary.size() >= 5)
        result.matchedStars = safeMatchedStarCount(summary[4]);
    if (result.success && (!hasCenter || !validPlateSolution(result))) {
        result.success = false;
        result.error = "PlateSolve3 returned an incomplete or invalid WCS solution";
    } else if (!result.success) {
        result.error = "PlateSolve3 did not find a solution";
    }
    return result;
}

std::optional<PlateImageTranslation> estimatePlateImageTranslation(
    const std::vector<PlateImagePoint>& reference,
    const std::vector<PlateImagePoint>& current,
    double maximumShiftPixels,
    double matchTolerancePixels)
{
    if (reference.size() < 3 || current.size() < 3 ||
        !std::isfinite(maximumShiftPixels) || maximumShiftPixels <= 0.0 ||
        !std::isfinite(matchTolerancePixels) || matchTolerancePixels <= 0.0)
        return std::nullopt;

    const auto count = [](const std::vector<PlateImagePoint>& points) {
        return std::min<std::size_t>(points.size(), 32);
    };
    const auto required = static_cast<int>(std::min<std::size_t>(
        5, std::max<std::size_t>(3, std::min(count(reference), count(current)) / 4)));
    const double toleranceSquared = matchTolerancePixels * matchTolerancePixels;
    std::optional<PlateImageTranslation> best;
    std::optional<PlateImageTranslation> runnerUp;

    for (std::size_t i = 0; i < count(reference); ++i) {
        const auto& origin = reference[i];
        if (!std::isfinite(origin.xPixels) || !std::isfinite(origin.yPixels)) continue;
        for (std::size_t j = 0; j < count(current); ++j) {
            const auto& destination = current[j];
            if (!std::isfinite(destination.xPixels) ||
                !std::isfinite(destination.yPixels)) continue;
            const double dx = destination.xPixels - origin.xPixels;
            const double dy = destination.yPixels - origin.yPixels;
            if (std::hypot(dx, dy) > maximumShiftPixels) continue;

            std::vector<bool> used(count(current));
            std::vector<double> offsetsX;
            std::vector<double> offsetsY;
            offsetsX.reserve(count(reference));
            offsetsY.reserve(count(reference));
            double separationSquared = 0.0;
            for (std::size_t k = 0; k < count(reference); ++k) {
                const auto& point = reference[k];
                double nearestSquared = toleranceSquared;
                std::size_t nearest = count(current);
                for (std::size_t m = 0; m < count(current); ++m) {
                    if (used[m]) continue;
                    const double errorX = current[m].xPixels - point.xPixels - dx;
                    const double errorY = current[m].yPixels - point.yPixels - dy;
                    const double squared = errorX * errorX + errorY * errorY;
                    if (squared < nearestSquared) {
                        nearestSquared = squared;
                        nearest = m;
                    }
                }
                if (nearest == count(current)) continue;
                used[nearest] = true;
                offsetsX.push_back(current[nearest].xPixels - point.xPixels);
                offsetsY.push_back(current[nearest].yPixels - point.yPixels);
                if (offsetsX.size() > 1) {
                    const double spreadX = point.xPixels - origin.xPixels;
                    const double spreadY = point.yPixels - origin.yPixels;
                    separationSquared = std::max(separationSquared,
                                                  spreadX * spreadX + spreadY * spreadY);
                }
            }
            if (static_cast<int>(offsetsX.size()) < required ||
                separationSquared < 40.0 * 40.0) continue;

            const auto middle = offsetsX.begin() + offsetsX.size() / 2;
            std::nth_element(offsetsX.begin(), middle, offsetsX.end());
            const double medianX = *middle;
            std::nth_element(offsetsY.begin(), offsetsY.begin() + offsetsY.size() / 2,
                             offsetsY.end());
            const double medianY = offsetsY[offsetsY.size() / 2];
            double errorSquared = 0.0;
            for (std::size_t k = 0; k < offsetsX.size(); ++k) {
                const double ex = offsetsX[k] - medianX;
                const double ey = offsetsY[k] - medianY;
                errorSquared += ex * ex + ey * ey;
            }
            PlateImageTranslation candidate{
                medianX, medianY, static_cast<int>(offsetsX.size()),
                std::sqrt(errorSquared / static_cast<double>(offsetsX.size()))};
            const auto better = [](const PlateImageTranslation& a,
                                   const PlateImageTranslation& b) {
                return a.matchedPoints > b.matchedPoints ||
                    (a.matchedPoints == b.matchedPoints && a.rmsPixels < b.rmsPixels);
            };
            if (!best || better(candidate, *best)) {
                if (best && std::hypot(candidate.xPixels - best->xPixels,
                                       candidate.yPixels - best->yPixels) >
                                2.0 * matchTolerancePixels)
                    runnerUp = best;
                best = candidate;
            } else if (std::hypot(candidate.xPixels - best->xPixels,
                                  candidate.yPixels - best->yPixels) >
                           2.0 * matchTolerancePixels &&
                       (!runnerUp || better(candidate, *runnerUp))) {
                runnerUp = candidate;
            }
        }
    }
    if (!best || best->rmsPixels > matchTolerancePixels * 0.65 ||
        (runnerUp && runnerUp->matchedPoints >= best->matchedPoints - 1 &&
         runnerUp->rmsPixels <= best->rmsPixels + matchTolerancePixels * 0.25))
        return std::nullopt;
    return best;
}

PlateSolveResult propagatePlateSolutionByMountDelta(
    const PlateSolveResult& anchorSolution,
    double anchorMountRightAscensionHours,
    double anchorMountDeclinationDegrees,
    double currentMountRightAscensionHours,
    double currentMountDeclinationDegrees)
{
    auto wrapHours = [](double value) {
        value = std::fmod(value, 24.0);
        return value < 0.0 ? value + 24.0 : value;
    };

    PlateSolveResult result = anchorSolution;
    const double deltaRightAscensionHours = std::remainder(
        currentMountRightAscensionHours - anchorMountRightAscensionHours, 24.0);
    result.rightAscensionHours = wrapHours(
        anchorSolution.rightAscensionHours + deltaRightAscensionHours);
    result.declinationDegrees = std::clamp(
        anchorSolution.declinationDegrees +
            (currentMountDeclinationDegrees - anchorMountDeclinationDegrees),
        -90.0, 90.0);
    result.method = anchorSolution.method + " + mount delta";
    return result;
}

bool plausibleOpticalWcsUpdate(
    const PlateSolveResult& optical,
    const PlateSolveResult& current,
    const std::optional<PlateSolveResult>& mountPrediction,
    const PlateImageTranslation& translation,
    std::size_t referenceSources,
    std::size_t currentSources,
    double fieldDiagonalDegrees,
    bool mountMoved)
{
    if (!validPlateSolution(optical) || !validPlateSolution(current) ||
        !std::isfinite(fieldDiagonalDegrees) || fieldDiagonalDegrees <= 0.0 ||
        !std::isfinite(translation.rmsPixels) ||
        translation.matchedPoints < 5 || translation.rmsPixels > 3.0 ||
        referenceSources < 5 || currentSources < 5 ||
        static_cast<std::size_t>(translation.matchedPoints) * 2 <
            std::min(referenceSources, currentSources)) {
        return false;
    }

    const PlateSolveResult* expected = &current;
    if (mountMoved) {
        if (!mountPrediction || !validPlateSolution(*mountPrediction)) return false;
        expected = &*mountPrediction;
    }
    constexpr double radiansPerDegree = std::numbers::pi / 180.0;
    const double dec1 = optical.declinationDegrees * radiansPerDegree;
    const double dec2 = expected->declinationDegrees * radiansPerDegree;
    const double deltaRa = std::remainder(
        (optical.rightAscensionHours - expected->rightAscensionHours) *
            15.0 * radiansPerDegree,
        2.0 * std::numbers::pi);
    const double cosine = std::clamp(
        std::sin(dec1) * std::sin(dec2) +
            std::cos(dec1) * std::cos(dec2) * std::cos(deltaRa),
        -1.0, 1.0);
    const double disagreementDegrees = std::acos(cosine) / radiansPerDegree;
    const double allowedDegrees = mountMoved
        ? std::max(0.01, fieldDiagonalDegrees * 0.12)
        : std::max(0.005, fieldDiagonalDegrees * 0.04);
    return disagreementDegrees <= allowedDegrees;
}

bool shouldPropagateMountWcsDelta(
    bool trackingReported, bool trackingEnabled,
    bool mountInMotion, bool commandedMotion)
{
    return mountInMotion || commandedMotion ||
        (trackingReported && !trackingEnabled);
}

bool allowEncoderOnlyWcsUpdate(
    bool trackingEnabled, bool explicitMotion,
    bool stationaryStarField) noexcept
{
    if (stationaryStarField) return false;
    return !trackingEnabled || explicitMotion;
}

bool detectExternalMountMotion(
    double previousRightAscensionHours,
    double previousDeclinationDegrees,
    double currentRightAscensionHours,
    double currentDeclinationDegrees,
    double elapsedSeconds) noexcept
{
    if (!std::isfinite(previousRightAscensionHours) ||
        !std::isfinite(previousDeclinationDegrees) ||
        !std::isfinite(currentRightAscensionHours) ||
        !std::isfinite(currentDeclinationDegrees) ||
        !std::isfinite(elapsedSeconds) || elapsedSeconds <= 0.0 ||
        elapsedSeconds >= 10.0) return false;
    const double raDegrees = std::remainder(
        (currentRightAscensionHours - previousRightAscensionHours) * 15.0,
        360.0) * std::cos(
            (currentDeclinationDegrees + previousDeclinationDegrees) *
            std::numbers::pi / 360.0);
    const double movementDegrees = std::hypot(
        raDegrees, currentDeclinationDegrees - previousDeclinationDegrees);
    // 0.0063 deg/s exceeds sidereal-rate coordinate drift; the 0.01 deg
    // floor absorbs ASCOM rounding and irregular polling intervals.
    return movementDegrees > std::max(
        0.01, 0.005 + elapsedSeconds * 0.0063);
}

std::optional<PlateImagePoint> projectEquatorialToImage(
    const PlateSolveResult& solution,
    double imageWidthPixels,
    double imageHeightPixels,
    double rightAscensionHours,
    double declinationDegrees)
{
    if (!validPlateSolution(solution) ||
        !std::isfinite(imageWidthPixels) || !std::isfinite(imageHeightPixels) ||
        imageWidthPixels <= 0.0 || imageHeightPixels <= 0.0 ||
        !std::isfinite(rightAscensionHours) ||
        !std::isfinite(declinationDegrees) || declinationDegrees < -90.0 ||
        declinationDegrees > 90.0) {
        return std::nullopt;
    }

    constexpr double toRadians = std::numbers::pi / 180.0;
    const double ra0 = solution.rightAscensionHours * 15.0 * toRadians;
    const double dec0 = solution.declinationDegrees * toRadians;
    const double ra = rightAscensionHours * 15.0 * toRadians;
    const double dec = declinationDegrees * toRadians;
    const double deltaRa = std::remainder(ra - ra0,
                                          2.0 * std::numbers::pi);
    const double cosDistance = std::sin(dec0) * std::sin(dec) +
        std::cos(dec0) * std::cos(dec) * std::cos(deltaRa);
    if (cosDistance <= 0.0) return std::nullopt;

    const double east = std::cos(dec) * std::sin(deltaRa) /
                        cosDistance * kArcsecondsPerRadian /
                        solution.pixelScaleArcseconds;
    const double north = (std::cos(dec0) * std::sin(dec) -
        std::sin(dec0) * std::cos(dec) * std::cos(deltaRa)) /
        cosDistance * kArcsecondsPerRadian /
        solution.pixelScaleArcseconds;
    const double rotation = solution.rotationDegrees * toRadians;
    // At zero rotation celestial north is screen-up and east is screen-left.
    // The same clockwise camera rotation must be applied to both basis axes.
    // Using +east*sin(rotation) for y makes the transform singular at 45°
    // and prevents a 180° meridian flip from rotating every overlay correctly.
    double x = -east * std::cos(rotation) + north * std::sin(rotation);
    const double y = -east * std::sin(rotation) - north * std::cos(rotation);
    if (solution.mirrored) x = -x;
    return PlateImagePoint{imageWidthPixels * 0.5 + x,
                           imageHeightPixels * 0.5 + y};
}

std::optional<PlateSkyCoordinate> unprojectImageToEquatorial(
    const PlateSolveResult& solution,
    double imageWidthPixels,
    double imageHeightPixels,
    double imageX,
    double imageY)
{
    if (!validPlateSolution(solution) ||
        !std::isfinite(imageWidthPixels) || !std::isfinite(imageHeightPixels) ||
        imageWidthPixels <= 0.0 || imageHeightPixels <= 0.0 ||
        !std::isfinite(imageX) || !std::isfinite(imageY)) {
        return std::nullopt;
    }

    double screenX = imageX - imageWidthPixels * 0.5;
    const double screenY = imageY - imageHeightPixels * 0.5;
    if (solution.mirrored) screenX = -screenX;
    const double rotation = solution.rotationDegrees /
                            kDegreesPerRadian;
    const double eastPixels = -std::cos(rotation) * screenX -
                              std::sin(rotation) * screenY;
    const double northPixels = std::sin(rotation) * screenX -
                               std::cos(rotation) * screenY;
    const double xi = eastPixels * solution.pixelScaleArcseconds /
                      kArcsecondsPerRadian;
    const double eta = northPixels * solution.pixelScaleArcseconds /
                       kArcsecondsPerRadian;
    const double rho = std::hypot(xi, eta);
    const double ra0 = solution.rightAscensionHours * 15.0 /
                       kDegreesPerRadian;
    const double dec0 = solution.declinationDegrees /
                        kDegreesPerRadian;
    if (rho < 1.0e-15) {
        return PlateSkyCoordinate{solution.rightAscensionHours,
                                  solution.declinationDegrees};
    }
    const double angularDistance = std::atan(rho);
    const double sinDistance = std::sin(angularDistance);
    const double cosDistance = std::cos(angularDistance);
    const double declination = std::asin(std::clamp(
        cosDistance * std::sin(dec0) +
            eta * sinDistance * std::cos(dec0) / rho,
        -1.0, 1.0));
    double rightAscension = ra0 + std::atan2(
        xi * sinDistance,
        rho * std::cos(dec0) * cosDistance -
            eta * std::sin(dec0) * sinDistance);
    rightAscension = std::fmod(rightAscension,
                               2.0 * std::numbers::pi);
    if (rightAscension < 0.0) rightAscension += 2.0 * std::numbers::pi;
    return PlateSkyCoordinate{
        rightAscension * kDegreesPerRadian / 15.0,
        declination * kDegreesPerRadian};
}

std::optional<PlateSolveResult> derivePlateCenterFromKnownImagePoint(
    const PlateSolveResult& cameraGeometry,
    double imageWidthPixels,
    double imageHeightPixels,
    double targetRightAscensionHours,
    double targetDeclinationDegrees,
    double targetImageX,
    double targetImageY)
{
    if (!validPlateSolution(cameraGeometry) ||
        !std::isfinite(imageWidthPixels) || !std::isfinite(imageHeightPixels) ||
        imageWidthPixels <= 0.0 || imageHeightPixels <= 0.0 ||
        !std::isfinite(targetRightAscensionHours) ||
        !std::isfinite(targetDeclinationDegrees) ||
        targetDeclinationDegrees < -90.0 || targetDeclinationDegrees > 90.0 ||
        !std::isfinite(targetImageX) || !std::isfinite(targetImageY)) {
        return std::nullopt;
    }

    auto wrapHours = [](double value) {
        value = std::fmod(value, 24.0);
        return value < 0.0 ? value + 24.0 : value;
    };

    PlateSolveResult result = cameraGeometry;
    result.success = true;
    result.rightAscensionHours = wrapHours(targetRightAscensionHours);
    result.declinationDegrees = std::clamp(targetDeclinationDegrees,
                                           -89.999999, 89.999999);
    result.method = cameraGeometry.method + " + detected target sync";

    constexpr double rightAscensionStepHours = 1.0e-6;
    constexpr double declinationStepDegrees = 1.0e-5;
    for (int iteration = 0; iteration < 12; ++iteration) {
        const auto current = projectEquatorialToImage(
            result, imageWidthPixels, imageHeightPixels,
            targetRightAscensionHours, targetDeclinationDegrees);
        if (!current) return std::nullopt;
        const double residualX = current->xPixels - targetImageX;
        const double residualY = current->yPixels - targetImageY;
        if (std::hypot(residualX, residualY) < 1.0e-4) return result;

        auto shiftedRa = result;
        shiftedRa.rightAscensionHours = wrapHours(
            result.rightAscensionHours + rightAscensionStepHours);
        auto shiftedDec = result;
        shiftedDec.declinationDegrees = std::clamp(
            result.declinationDegrees + declinationStepDegrees,
            -89.999999, 89.999999);
        const auto raPoint = projectEquatorialToImage(
            shiftedRa, imageWidthPixels, imageHeightPixels,
            targetRightAscensionHours, targetDeclinationDegrees);
        const auto decPoint = projectEquatorialToImage(
            shiftedDec, imageWidthPixels, imageHeightPixels,
            targetRightAscensionHours, targetDeclinationDegrees);
        if (!raPoint || !decPoint) return std::nullopt;

        const double j11 = (raPoint->xPixels - current->xPixels) /
                           rightAscensionStepHours;
        const double j21 = (raPoint->yPixels - current->yPixels) /
                           rightAscensionStepHours;
        const double j12 = (decPoint->xPixels - current->xPixels) /
                           declinationStepDegrees;
        const double j22 = (decPoint->yPixels - current->yPixels) /
                           declinationStepDegrees;
        const double determinant = j11 * j22 - j12 * j21;
        if (!std::isfinite(determinant) || std::abs(determinant) < 1.0e-9)
            return std::nullopt;
        const double deltaRaHours =
            (j22 * residualX - j12 * residualY) / determinant;
        const double deltaDecDegrees =
            (-j21 * residualX + j11 * residualY) / determinant;
        if (!std::isfinite(deltaRaHours) || !std::isfinite(deltaDecDegrees))
            return std::nullopt;
        result.rightAscensionHours = wrapHours(
            result.rightAscensionHours - deltaRaHours);
        result.declinationDegrees = std::clamp(
            result.declinationDegrees - deltaDecDegrees,
            -89.999999, 89.999999);
    }

    const auto finalPoint = projectEquatorialToImage(
        result, imageWidthPixels, imageHeightPixels,
        targetRightAscensionHours, targetDeclinationDegrees);
    if (!finalPoint || std::hypot(finalPoint->xPixels - targetImageX,
                                  finalPoint->yPixels - targetImageY) > 0.1) {
        return std::nullopt;
    }
    return result;
}

} // namespace planetcapture
