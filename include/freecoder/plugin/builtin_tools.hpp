#pragma once

#include "freecoder/core/result.hpp"

namespace freecoder::plugin {

class ToolRegistry;

/// Register the built-in file tools into `registry`:
///
///   * `read`  — read a text file
///   * `write` — write a text file, returning a unified diff of the change
///   * `edit`  — replace text in a file, returning a unified diff of the change
///   * `list`  — list a directory
///
/// `write`/`edit` results carry a `diff` field so a UI can render the change.
[[nodiscard]] core::Status register_file_tools(ToolRegistry& registry);

}  // namespace freecoder::plugin
