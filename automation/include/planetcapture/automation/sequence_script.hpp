#pragma once

#include "planetcapture/automation/sequence_engine.hpp"

#include <string_view>

namespace planetcapture {

[[nodiscard]] SequencePlan parseSequenceScript(std::string_view script);

} // namespace planetcapture
