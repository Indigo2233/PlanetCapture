#include "planetcapture/automation/sequence_script.hpp"

#include "sequence_blocks.hpp"

#include <charconv>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace planetcapture {
namespace {

std::int64_t parseInteger(const std::string& value, std::size_t line)
{
    std::int64_t result{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    if (error != std::errc{} || end != value.data() + value.size()) {
        throw std::invalid_argument("Invalid integer on sequence script line " +
                                    std::to_string(line));
    }
    return result;
}

std::string uppercase(std::string value)
{
    for (auto& character : value) {
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    }
    return value;
}

double parseNumber(const std::string& value, std::size_t line)
{
    std::size_t parsed{};
    double result{};
    try {
        result = std::stod(value, &parsed);
    } catch (const std::exception&) {
        throw std::invalid_argument("Invalid number on sequence script line " +
                                    std::to_string(line));
    }
    if (parsed != value.size() || !std::isfinite(result)) {
        throw std::invalid_argument("Invalid number on sequence script line " +
                                    std::to_string(line));
    }
    return result;
}

} // namespace

SequencePlan parseSequenceScript(std::string_view script)
{
    constexpr std::size_t kMaximumScriptBytes = 1024U * 1024U;
    constexpr std::size_t kMaximumSteps = 10'000;
    constexpr std::int64_t kMaximumDurationMilliseconds = 24LL * 60LL * 60LL * 1000LL;
    if (script.size() > kMaximumScriptBytes) {
        throw std::invalid_argument("Sequence script exceeds the 1 MiB limit");
    }
    SequencePlan plan;
    std::uint32_t maximumAttempts = 1;
    std::istringstream input{std::string(script)};
    std::string lineText;
    std::size_t lineNumber = 0;
    while (std::getline(input, lineText)) {
        ++lineNumber;
        const auto comment = lineText.find('#');
        if (comment != std::string::npos) {
            lineText.erase(comment);
        }
        std::istringstream line(lineText);
        std::string command;
        if (!(line >> command)) {
            continue;
        }
        command = uppercase(std::move(command));
        const auto ensureNoExtra = [&] {
            std::string extra;
            if (line >> extra) {
                throw std::invalid_argument("Unexpected text on sequence script line " +
                                            std::to_string(lineNumber));
            }
        };
        const auto append = [&](SequenceStep step) {
            step.maximumAttempts = maximumAttempts;
            plan.steps.push_back(std::move(step));
            if (plan.steps.size() > kMaximumSteps) {
                throw std::invalid_argument("Sequence script has too many steps");
            }
        };

        if (auto special = parseSequencePart(command, line, lineNumber)) {
            append(std::move(*special));
            continue;
        }
        std::string argument;
        if (command == "CENTER" || command == "MAX_ROI" || command == "PARK" ||
            command == "UNPARK" || command == "ABORT_SLEW") {
            ensureNoExtra();
            SequenceAction action = SequenceAction::CenterTarget;
            std::string label = "center target";
            if (command == "MAX_ROI") {
                action = SequenceAction::SetMaximumRoi;
                label = "maximum ROI";
            } else if (command == "PARK") {
                action = SequenceAction::ParkMount;
                label = "park mount";
            } else if (command == "UNPARK") {
                action = SequenceAction::UnparkMount;
                label = "unpark mount";
            } else if (command == "ABORT_SLEW") {
                action = SequenceAction::AbortMountSlew;
                label = "abort mount slew";
            }
            append({action, std::move(label)});
            continue;
        }
        if (!(line >> argument)) {
            throw std::invalid_argument("Missing argument on sequence script line " +
                                        std::to_string(lineNumber));
        }
        if (command == "CYCLES") {
            const auto value = parseInteger(argument, lineNumber);
            if (value <= 0 || value > 10'000) {
                throw std::invalid_argument("Sequence cycle count is outside [1, 10000]");
            }
            plan.cycles = static_cast<std::uint32_t>(value);
        } else if (command == "RETRIES") {
            const auto value = parseInteger(argument, lineNumber);
            if (value <= 0 || value > 10) {
                throw std::invalid_argument("Sequence retry count is outside [1, 10]");
            }
            maximumAttempts = static_cast<std::uint32_t>(value);
        } else if (command == "FILTER") {
            const auto value = parseInteger(argument, lineNumber);
            if (value < 0 || value > std::numeric_limits<std::uint32_t>::max()) {
                throw std::invalid_argument("Filter slot is outside the supported range");
            }
            append({SequenceAction::SelectFilter, "select filter", value});
        } else if (command == "CAPTURE") {
            const auto value = parseInteger(argument, lineNumber);
            if (value <= 0 || value > kMaximumDurationMilliseconds) {
                throw std::invalid_argument("Capture duration is outside (0, 24 hours]");
            }
            append({SequenceAction::Capture, "timed capture", 0,
                    std::chrono::milliseconds(value)});
        } else if (command == "CAPTURE_SECONDS") {
            const auto value = parseInteger(argument, lineNumber);
            if (value <= 0 || value > 24LL * 60LL * 60LL) {
                throw std::invalid_argument("Capture seconds are outside (0, 86400]");
            }
            append({SequenceAction::Capture, "timed capture", 0,
                    std::chrono::seconds(value)});
        } else if (command == "CAPTURE_FRAMES") {
            const auto value = parseInteger(argument, lineNumber);
            if (value <= 0 || value > 1'000'000) {
                throw std::invalid_argument("Capture frame count is outside [1, 1000000]");
            }
            append({SequenceAction::CaptureFrames, "frame-limited capture", value});
        } else if (command == "CAPTURE_MB") {
            const auto value = parseInteger(argument, lineNumber);
            if (value <= 0 || value > 1'000'000) {
                throw std::invalid_argument("Capture size is outside [1, 1000000] MiB");
            }
            append({SequenceAction::CaptureMegabytes, "size-limited capture", value});
        } else if (command == "WAIT") {
            const auto value = parseInteger(argument, lineNumber);
            if (value < 0 || value > kMaximumDurationMilliseconds) {
                throw std::invalid_argument("Wait duration is outside [0, 24 hours]");
            }
            append({SequenceAction::Wait, "wait", 0,
                    std::chrono::milliseconds(value)});
        } else if (command == "WAIT_SECONDS") {
            const auto value = parseInteger(argument, lineNumber);
            if (value < 0 || value > 24LL * 60LL * 60LL) {
                throw std::invalid_argument("Wait seconds are outside [0, 86400]");
            }
            append({SequenceAction::Wait, "wait", 0,
                    std::chrono::seconds(value)});
        } else if (command == "FOCUS") {
            const auto value = parseInteger(argument, lineNumber);
            if (value < 0 || value > std::numeric_limits<std::int32_t>::max()) {
                throw std::invalid_argument("Focus position is outside the supported range");
            }
            append({SequenceAction::MoveFocuser, "move focuser", value});
        } else if (command == "EXPOSURE_US") {
            const auto value = parseInteger(argument, lineNumber);
            if (value <= 0 || value > 24LL * 60LL * 60LL * 1'000'000LL) {
                throw std::invalid_argument("Exposure is outside (0, 24 hours]");
            }
            append({SequenceAction::SetExposure, "set exposure", value});
        } else if (command == "GAIN") {
            const auto value = parseInteger(argument, lineNumber);
            if (value < 0 || value > std::numeric_limits<std::int32_t>::max()) {
                throw std::invalid_argument("Gain is outside the supported range");
            }
            append({SequenceAction::SetGain, "set gain", value});
        } else if (command == "FPS") {
            const auto value = parseNumber(argument, lineNumber);
            if (value < 0.1 || value > 10'000.0) {
                throw std::invalid_argument("Frame rate is outside [0.1, 10000]");
            }
            append({SequenceAction::SetFrameRate, "set frame rate",
                    static_cast<std::int64_t>(std::llround(value * 1000.0))});
        } else if (command == "BINNING") {
            const auto value = parseInteger(argument, lineNumber);
            if (value <= 0 || value > 16) {
                throw std::invalid_argument("Binning is outside [1, 16]");
            }
            append({SequenceAction::SetBinning, "set binning", value});
        } else if (command == "SLEW") {
            const auto ra = parseNumber(argument, lineNumber);
            if (!(line >> argument)) {
                throw std::invalid_argument(
                    "SLEW requires ra_hours and dec_degrees on sequence script line " +
                    std::to_string(lineNumber));
            }
            const auto dec = parseNumber(argument, lineNumber);
            if (ra < 0.0 || ra >= 24.0 || dec < -90.0 || dec > 90.0) {
                throw std::invalid_argument("Slew coordinates are outside RA [0,24) / Dec [-90,90]");
            }
            SequenceStep step{SequenceAction::SlewCoordinates, "slew coordinates"};
            step.arguments[0] = static_cast<std::int64_t>(std::llround(ra * 1'000'000.0));
            step.arguments[1] = static_cast<std::int64_t>(std::llround(dec * 1'000'000.0));
            ensureNoExtra();
            append(std::move(step));
            continue;
        } else if (command == "TARGET") {
            SequenceStep step{SequenceAction::SlewTarget, "slew catalog target"};
            step.textArguments[0] = uppercase(argument);
            ensureNoExtra();
            append(std::move(step));
            continue;
        } else if (command == "TRACKING") {
            const auto value = uppercase(argument);
            const bool enabled = value == "ON" || value == "TRUE" || value == "1";
            if (!enabled && value != "OFF" && value != "FALSE" && value != "0") {
                throw std::invalid_argument("TRACKING requires ON or OFF");
            }
            append({SequenceAction::SetTracking, "set mount tracking", enabled ? 1 : 0});
        } else if (command == "TRACK_RATE") {
            const auto value = uppercase(argument);
            const std::array<std::string, 4> names{"SIDEREAL", "LUNAR", "SOLAR", "KING"};
            const auto found = std::find(names.cbegin(), names.cend(), value);
            if (found == names.cend()) {
                throw std::invalid_argument(
                    "TRACK_RATE requires SIDEREAL, LUNAR, SOLAR, or KING");
            }
            append({SequenceAction::SetTrackingRate, "set mount tracking rate",
                    static_cast<std::int64_t>(std::distance(names.cbegin(), found))});
        } else if (command == "ROI") {
            SequenceStep step{SequenceAction::SetRoi, "set ROI"};
            step.arguments[0] = parseInteger(argument, lineNumber);
            for (std::size_t index = 1; index < step.arguments.size(); ++index) {
                if (!(line >> argument)) {
                    throw std::invalid_argument("ROI requires x y width height on sequence script line " +
                                                std::to_string(lineNumber));
                }
                step.arguments[index] = parseInteger(argument, lineNumber);
            }
            if (step.arguments[0] < 0 || step.arguments[1] < 0 ||
                step.arguments[2] <= 0 || step.arguments[3] <= 0 ||
                step.arguments[0] > std::numeric_limits<std::int32_t>::max() ||
                step.arguments[1] > std::numeric_limits<std::int32_t>::max() ||
                step.arguments[2] > std::numeric_limits<std::int32_t>::max() ||
                step.arguments[3] > std::numeric_limits<std::int32_t>::max()) {
                throw std::invalid_argument("ROI values are outside the supported range");
            }
            ensureNoExtra();
            append(std::move(step));
            continue;
        } else if (command == "DITHER") {
            const auto value = parseNumber(argument, lineNumber);
            if (value < 0.1 || value > 100.0) {
                throw std::invalid_argument("Dither amount is outside [0.1, 100] pixels");
            }
            append({SequenceAction::Dither, "dither", static_cast<std::int64_t>(
                        std::llround(value * 1000.0))});
        } else if (command == "WAIT_GUIDING" || command == "IF_SAFE") {
            const auto value = parseInteger(argument, lineNumber);
            if (value <= 0 || value > kMaximumDurationMilliseconds) {
                throw std::invalid_argument("Condition timeout is outside (0, 24 hours]");
            }
            append({command == "WAIT_GUIDING" ? SequenceAction::WaitGuiding
                                                : SequenceAction::RequireSafe,
                    command == "WAIT_GUIDING" ? "wait for guiding" : "require safe",
                    0, std::chrono::milliseconds(value)});
        } else if (command == "WAIT_ALTITUDE") {
            const auto altitude = parseNumber(argument, lineNumber);
            if (altitude < -90.0 || altitude > 90.0) {
                throw std::invalid_argument("Altitude is outside [-90, 90]");
            }
            if (!(line >> argument)) {
                throw std::invalid_argument("WAIT_ALTITUDE requires degrees and timeout_ms on sequence script line " +
                                            std::to_string(lineNumber));
            }
            const auto timeout = parseInteger(argument, lineNumber);
            if (timeout <= 0 || timeout > kMaximumDurationMilliseconds) {
                throw std::invalid_argument("Altitude timeout is outside (0, 24 hours]");
            }
            append({SequenceAction::WaitAltitude, "wait for altitude",
                    static_cast<std::int64_t>(std::llround(altitude * 1000.0)),
                    std::chrono::milliseconds(timeout)});
        } else if (command == "WAIT_TIME") {
            SequenceStep step{SequenceAction::WaitUntilTime, "wait until time"};
            step.textArguments[0] = argument;
            ensureNoExtra();
            append(std::move(step));
            continue;
        } else if (command == "WAIT_DEVICE") {
            SequenceStep step{SequenceAction::WaitDevice, "wait for device"};
            step.textArguments[0] = argument;
            for (std::size_t index = 1; index < step.textArguments.size(); ++index) {
                if (!(line >> step.textArguments[index])) {
                    throw std::invalid_argument(
                        "WAIT_DEVICE requires device member expected timeout_ms on sequence script line " +
                        std::to_string(lineNumber));
                }
            }
            const auto timeout = parseInteger(step.textArguments[3], lineNumber);
            if (timeout <= 0 || timeout > kMaximumDurationMilliseconds) {
                throw std::invalid_argument("Device wait timeout is outside (0, 24 hours]");
            }
            step.duration = std::chrono::milliseconds(timeout);
            ensureNoExtra();
            append(std::move(step));
            continue;
        } else {
            throw std::invalid_argument("Unknown command on sequence script line " +
                                        std::to_string(lineNumber));
        }
        std::string extra;
        if (line >> extra) {
            throw std::invalid_argument("Unexpected text on sequence script line " +
                                        std::to_string(lineNumber));
        }
    }
    if (plan.steps.empty()) {
        throw std::invalid_argument("Sequence script contains no executable steps");
    }
    return compileSequenceBlocks(std::move(plan));
}

} // namespace planetcapture
