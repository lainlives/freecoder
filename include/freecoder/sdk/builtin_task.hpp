#pragma once

#include "freecoder/core/result.hpp"

namespace freecoder::plugin {
class ToolRegistry;
}  // namespace freecoder::plugin

namespace freecoder::sdk {

/// Register the `task` tool, which runs a nested agent loop (a subagent) for a
/// self-contained subtask and returns its result.
///
/// The tool uses the `model` and `tools` from its `ToolContext`, so it only
/// works when invoked from within an agent run (the subagent reuses the same
/// model and every registered tool except `task` itself, to avoid recursion).
[[nodiscard]] core::Status register_task_tools(plugin::ToolRegistry& registry);

}  // namespace freecoder::sdk
