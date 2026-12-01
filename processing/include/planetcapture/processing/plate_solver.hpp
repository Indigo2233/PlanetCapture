#pragma once

#include <filesystem>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace planetcapture {

enum class PlateSolverKind { Astap, PlateSolve3, Sparse };

struct PlateSolveRequest {
    std::filesystem::path imagePath;
    std::optional<double> hintRightAscensionHours;
    std::optional<double> hintDeclinationDegrees;
    double fieldWidthDegrees{};
    double fieldHeightDegrees{};
    double searchRadiusDegrees{30.0};
    int downsample{}; // zero asks the solver to choose
    int maximumStars{500};
    bool blind{};
    double pixelScaleArcseconds{};
    std::filesystem::path catalogDirectory;
};

struct PlateSolverProcess {
    std::filesystem::path executable;
    std::vector<std::string> arguments;
    std::filesystem::path resultPath;
};

struct PlateSolveResult {
    bool success{};
    double rightAscensionHours{};
    double declinationDegrees{};
    double pixelScaleArcseconds{};
    double rotationDegrees{};
    bool mirrored{};
    int matchedStars{};
    std::string method;
    std::string warning;
    std::string error;
};

struct PlateImagePoint {
    double xPixels{};
    double yPixels{};
};

struct PlateImageTranslation {
    double xPixels{};
    double yPixels{};
    int matchedPoints{};
    double rmsPixels{};
};

// Reject weak or physically inconsistent image translations before they can
// replace a live WCS with an old solved centre (for example on a noisy frame
// after the original stars have left the camera field).
[[nodiscard]] bool plausibleOpticalWcsUpdate(
    const PlateSolveResult& optical,
    const PlateSolveResult& current,
    const std::optional<PlateSolveResult>& mountPrediction,
    const PlateImageTranslation& translation,
    std::size_t referenceSources,
    std::size_t currentSources,
    double fieldDiagonalDegrees,
    bool mountMoved);

// Match a translated stellar field. A mount coordinate change alone is not
// evidence that the optical field moved (notably while sidereal tracking).
[[nodiscard]] std::optional<PlateImageTranslation> estimatePlateImageTranslation(
    const std::vector<PlateImagePoint>& reference,
    const std::vector<PlateImagePoint>& current,
    double maximumShiftPixels,
    double matchTolerancePixels = 8.0);

struct PlateSkyCoordinate {
    double rightAscensionHours{};
    double declinationDegrees{};
};

[[nodiscard]] PlateSolverProcess buildPlateSolverProcess(
    PlateSolverKind kind, const std::filesystem::path& executable,
    const PlateSolveRequest& request);
[[nodiscard]] PlateSolveResult parseAstapResult(std::string_view iniText);
[[nodiscard]] PlateSolveResult parsePlateSolve3Result(std::string_view text);
// ASTAP reports several image-star extraction failures in its WARNING/ERROR
// fields.  A large downsample value can erase the few usable stars in a
// planetary-camera frame, so these diagnostics require *less* downsampling.
// Conversely, explicit excessive-star/memory diagnostics benefit from more.
[[nodiscard]] int recommendAstapRetryDownsample(
    int currentDownsample, std::string_view diagnostics,
    int maximumDownsample = 8) noexcept;
[[nodiscard]] PlateSolveResult propagatePlateSolutionByMountDelta(
    const PlateSolveResult& anchorSolution,
    double anchorMountRightAscensionHours,
    double anchorMountDeclinationDegrees,
    double currentMountRightAscensionHours,
    double currentMountDeclinationDegrees);

// Sidereal tracking alone does not imply an optical-field displacement.
// Explicit motion or an untracked mount does.
[[nodiscard]] bool shouldPropagateMountWcsDelta(
    bool trackingReported, bool trackingEnabled,
    bool mountInMotion, bool commandedMotion);
// Encoder coordinates alone cannot establish image motion while tracking.
// A confidently stationary star field vetoes even a reported mount move.
[[nodiscard]] bool allowEncoderOnlyWcsUpdate(
    bool trackingEnabled, bool explicitMotion,
    bool stationaryStarField) noexcept;
// A hand-controller jog may change the encoder coordinates while ASCOM keeps
// reporting Slewing=false. Ignore the small apparent drift of a tracking mount.
[[nodiscard]] bool detectExternalMountMotion(
    double previousRightAscensionHours,
    double previousDeclinationDegrees,
    double currentRightAscensionHours,
    double currentDeclinationDegrees,
    double elapsedSeconds) noexcept;
[[nodiscard]] std::optional<PlateImagePoint> projectEquatorialToImage(
    const PlateSolveResult& solution,
    double imageWidthPixels,
    double imageHeightPixels,
    double rightAscensionHours,
    double declinationDegrees);
[[nodiscard]] std::optional<PlateSkyCoordinate> unprojectImageToEquatorial(
    const PlateSolveResult& solution,
    double imageWidthPixels,
    double imageHeightPixels,
    double imageX,
    double imageY);
[[nodiscard]] std::optional<PlateSolveResult> derivePlateCenterFromKnownImagePoint(
    const PlateSolveResult& cameraGeometry,
    double imageWidthPixels,
    double imageHeightPixels,
    double targetRightAscensionHours,
    double targetDeclinationDegrees,
    double targetImageX,
    double targetImageY);
[[nodiscard]] std::string plateSolverName(PlateSolverKind kind);

} // namespace planetcapture
