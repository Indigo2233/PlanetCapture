#include "sequence_blocks.hpp"

#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>

namespace planetcapture
{
namespace
{
struct AccessoryCommand
{
    const char *command;
    const char *type;
    const char *method;
    int argumentCount{};
};
constexpr AccessoryCommand accessories[]{{"ROTATE", "Rotator", "MoveAbsolute", 1},
                                         {"DOME_OPEN", "Dome", "OpenShutter"},
                                         {"DOME_CLOSE", "Dome", "CloseShutter"},
                                         {"DOME_PARK", "Dome", "Park"},
                                         {"DOME_HOME", "Dome", "FindHome"},
                                         {"DOME_AZ", "Dome", "SlewToAzimuth", 1},
                                         {"COVER_OPEN", "CoverCalibrator", "OpenCover"},
                                         {"COVER_CLOSE", "CoverCalibrator", "CloseCover"},
                                         {"FLAT_ON", "CoverCalibrator", "CalibratorOn", 1},
                                         {"FLAT_OFF", "CoverCalibrator", "CalibratorOff"},
                                         {"SWITCH_VALUE", "Switch", "SetSwitchValue", 2}};

std::int64_t integer(std::string_view text)
{
    std::int64_t result{};
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), result);
    if (text.empty() || ec != std::errc{} || end != text.data() + text.size())
        throw std::invalid_argument("expected integer");
    return result;
}

std::int64_t utcSeconds(std::string_view s)
{
    using namespace std::chrono;
    if (s.size() != 20 || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || s[16] != ':' ||
        s[19] != 'Z')
        throw std::invalid_argument("expected UTC as YYYY-MM-DDTHH:MM:SSZ");
    const auto number = [&](int start, int length) {
        return static_cast<int>(integer(s.substr(start, length)));
    };
    const auto date = year(number(0, 4)) / number(5, 2) / number(8, 2);
    const int h = number(11, 2), m = number(14, 2), sec = number(17, 2);
    if (!date.ok() || h < 0 || h > 23 || m < 0 || m > 59 || sec < 0 || sec > 59)
        throw std::invalid_argument("invalid UTC");
    return duration_cast<seconds>(
               (sys_days(date) + hours(h) + minutes(m) + seconds(sec)).time_since_epoch())
        .count();
}

using Steps = std::vector<SequenceStep>;
bool capture(SequenceAction action)
{
    return action == SequenceAction::Capture || action == SequenceAction::CaptureFrames ||
           action == SequenceAction::CaptureMegabytes;
}
void append(Steps &dest, SequenceStep step)
{
    if (dest.size() >= 10000)
        throw std::invalid_argument("Expanded sequence exceeds 10000 steps");
    dest.push_back(std::move(step));
}
bool trigger(const SequenceStep &node)
{
    return node.label == "ON_CAPTURE" || node.label == "ON_FILTER";
}

void emitSteps(const Steps &nodes, Steps &dest, std::vector<const SequenceStep *> triggers,
               bool inTrigger = false)
{
    for (const auto &node : nodes)
    {
        if (trigger(node))
        {
            if (inTrigger)
                throw std::invalid_argument("A trigger cannot register another trigger");
            triggers.push_back(&node);
        }
    }
    for (const auto &node : nodes)
    {
        if (trigger(node))
            continue;
        if (node.action == SequenceAction::BlockMarker)
        {
            if (node.label == "PARALLEL")
            {
                SequenceStep batch{SequenceAction::Parallel, "parallel"};
                std::set<std::string> devices;
                std::optional<SequenceStep> longestWait;
                for (const auto &child : node.children)
                {
                    if (child.action != SequenceAction::Wait &&
                        child.action != SequenceAction::Accessory)
                        throw std::invalid_argument(
                            "PARALLEL accepts waits and independent accessory actions");
                    if (child.action == SequenceAction::Wait)
                    {
                        if (!longestWait || child.duration > longestWait->duration)
                            longestWait = child;
                        continue;
                    }
                    if (!devices.insert(child.textArguments[0]).second)
                        throw std::invalid_argument("PARALLEL uses the same device twice: " +
                                                    child.textArguments[0]);
                    batch.children.push_back(child);
                }
                if (longestWait)
                    batch.children.push_back(std::move(*longestWait));
                append(dest, std::move(batch));
            }
            else if (node.label == "UNTIL_UTC")
            {
                const auto start = dest.size();
                append(dest, {SequenceAction::UntilUtc, "until UTC", node.value});
                emitSteps(node.children, dest, triggers, inTrigger);
                if (dest.size() == start + 1)
                    throw std::invalid_argument("UNTIL_UTC requires executable steps");
                SequenceStep back{SequenceAction::JumpBack, "next iteration"};
                back.destination = start;
                append(dest, std::move(back));
                dest[start].destination = dest.size();
            }
            else
            {
                const auto repeat = node.label == "REPEAT" ? node.value : 1;
                for (std::int64_t i = 0; i < repeat; ++i)
                {
                    const auto start = dest.size();
                    emitSteps(node.children, dest, triggers, inTrigger);
                    if (dest.size() == start)
                        throw std::invalid_argument("Instruction set requires executable steps");
                }
            }
            continue;
        }
        append(dest, node);
        for (const auto *event : triggers)
        {
            if (event->label == "ON_CAPTURE" ? !capture(node.action)
                                             : node.action != SequenceAction::SelectFilter)
                continue;
            SequenceStep gate{SequenceAction::TriggerGate, event->label, event->value};
            gate.arguments[0] = event->arguments[0];
            const auto idx = dest.size();
            append(dest, std::move(gate));
            emitSteps(event->children, dest, {}, true);
            dest[idx].destination = dest.size();
        }
    }
}
} // namespace

std::optional<SequenceStep> parseSequencePart(const std::string &command, std::istream &line,
                                              std::size_t lineNumber)
{
    const auto fail = [&](const std::string &reason) {
        return std::invalid_argument("Line " + std::to_string(lineNumber) + " (" + command +
                                     "): " + reason);
    };
    const auto end = [&] {
        std::string extra;
        if (line >> extra)
            throw fail("unexpected argument");
    };
    for (const auto &def : accessories)
    {
        if (command != def.command)
            continue;
        SequenceStep step{SequenceAction::Accessory, command};
        step.textArguments[0] = def.type;
        step.textArguments[1] = def.method;
        for (int i = 0; i < def.argumentCount; ++i)
        {
            std::string word;
            if (!(line >> word))
                throw fail("missing argument");
            double value{};
            const auto [ptr, ec] = std::from_chars(word.data(), word.data() + word.size(), value);
            if (ec != std::errc{} || ptr != word.data() + word.size() || !std::isfinite(value))
                throw fail("invalid number");
            if ((command == "ROTATE" || command == "DOME_AZ") && (value < 0 || value >= 360))
                throw fail("angle outside [0,360)");
            if ((command == "FLAT_ON" || (command == "SWITCH_VALUE" && i == 0)) &&
                (value < 0 || value > 2147483647 || std::floor(value) != value))
                throw fail("expected nonnegative integer");
            step.textArguments[2 + i] = word;
        }
        end();
        return step;
    }
    if (command != "GROUP" && command != "PARALLEL" && command != "END" && command != "REPEAT" &&
        command != "ON_CAPTURE" && command != "ON_FILTER" && command != "UNTIL_UTC")
        return {};
    SequenceStep step{SequenceAction::BlockMarker, command};
    step.arguments[0] = static_cast<std::int64_t>(lineNumber);
    if (command == "GROUP" || command == "PARALLEL")
        std::getline(line, step.textArguments[0]);
    else if (command != "END")
    {
        std::string arg;
        if (!(line >> arg))
            throw fail("missing argument");
        try
        {
            if (command == "UNTIL_UTC")
                step.value = utcSeconds(arg);
            else
            {
                step.value = integer(arg);
                if (step.value <= 0 || step.value > 10000)
                    throw std::invalid_argument("count outside [1,10000]");
            }
        }
        catch (const std::invalid_argument &e)
        {
            throw fail(e.what());
        }
    }
    end();
    return step;
}

SequencePlan compileSequenceBlocks(SequencePlan plan)
{
    Steps tree;
    std::vector<Steps *> stack{&tree};
    for (auto &step : plan.steps)
    {
        if (step.action == SequenceAction::BlockMarker && step.label == "END")
        {
            if (stack.size() == 1)
                throw std::invalid_argument("Unmatched END at line " +
                                            std::to_string(step.arguments[0]));
            if (stack.back()->empty())
                throw std::invalid_argument("Empty block before END at line " +
                                            std::to_string(step.arguments[0]));
            stack.pop_back();
        }
        else
        {
            auto &node = stack.back()->emplace_back(std::move(step));
            if (node.action == SequenceAction::BlockMarker)
            {
                if (stack.size() > 32)
                    throw std::invalid_argument("Sequence nesting exceeds 32 levels");
                stack.push_back(&node.children);
            }
        }
    }
    if (stack.size() != 1)
        throw std::invalid_argument("Instruction set is missing END");
    plan.steps.clear();
    emitSteps(tree, plan.steps, {});
    if (plan.steps.empty())
        throw std::invalid_argument("Sequence has no executable steps");
    return plan;
}
} // namespace planetcapture
