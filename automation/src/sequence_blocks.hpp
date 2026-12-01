#pragma once

#include "planetcapture/automation/sequence_engine.hpp"

#include <istream>
#include <optional>

namespace planetcapture
{
std::optional<SequenceStep> parseSequencePart(const std::string &command, std::istream &line,
                                              std::size_t lineNumber);
SequencePlan compileSequenceBlocks(SequencePlan plan);
} // namespace planetcapture
