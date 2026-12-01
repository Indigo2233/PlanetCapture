#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace planetcapture {

enum class CaptureOutputFormat { Ser, FitsSequence, Avi };
enum class CaptureLimitKind { Manual, Seconds, Frames, Megabytes };

struct CaptureProfile {
    std::uint32_t schemaVersion{3};
    std::string name;
    std::string target;
    std::string filter;
    CameraSettings camera;
    CaptureOutputFormat outputFormat{CaptureOutputFormat::Ser};
    std::filesystem::path outputDirectory;
    std::string subfolderPattern{"$$TARGETNAME$$/$$DATE$$"};
    std::string filenamePattern{
        "$$DATETIME$$_$$IMAGETYPE$$_$$FILTER$$_$$CAMERA$$_$$EXPOSUREMS$$ms_$$GAIN$$"};
    CaptureLimitKind limitKind{CaptureLimitKind::Manual};
    std::uint64_t limitValue{};
};

struct CaptureProfileValidation {
    bool valid{false};
    std::string message;
};

[[nodiscard]] CaptureProfileValidation validateCaptureProfile(
    const CaptureProfile& profile);

} // namespace planetcapture
