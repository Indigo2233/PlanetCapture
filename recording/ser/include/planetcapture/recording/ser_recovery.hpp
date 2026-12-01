#pragma once

#include "planetcapture/recording/ser_writer.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace planetcapture {

struct SerFileInspection {
    bool validHeader{false};
    bool finalized{false};
    bool hasTimestampTrailer{false};
    SerFormat format;
    std::uint32_t declaredFrames{};
    std::uint64_t recoverableFrames{};
    std::uint64_t trailingPartialBytes{};
    std::string message;
};

struct SerRepairResult {
    bool repaired{false};
    std::uint32_t recoveredFrames{};
    std::uint64_t discardedBytes{};
    std::string message;
};

struct SerByteOrderRepairResult {
    bool changed{false};
    std::string message;
};

[[nodiscard]] SerFileInspection inspectSerFile(const std::filesystem::path& path);
[[nodiscard]] SerRepairResult repairIncompleteSerFile(const std::filesystem::path& path);
// Corrects only the four-byte SER byte-order marker. This is intended for
// files written by PlanetCapture versions that stored little-endian pixels but
// used the non-interoperable marker value 1. Pixel payloads are never rewritten.
[[nodiscard]] SerByteOrderRepairResult markSerPixelsLittleEndian(
    const std::filesystem::path& path);

} // namespace planetcapture
