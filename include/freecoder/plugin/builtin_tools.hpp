#pragma once

#include "freecoder/core/result.hpp"

namespace freecoder::plugin {

class ToolRegistry;

/// Register the built-in file tools into `registry`:
///
///   * `file.read`  — read a text file
///   * `file.write` — write a text file, returning a unified diff of the change
///   * `file.edit`  — replace text in a file, returning a unified diff
///   * `file.patch` — apply a unified diff to the file(s) it names
///   * `file.list`  — list a directory
///
/// `file.write`/`file.edit` results carry a `diff` field so a UI can render the
/// change.
[[nodiscard]] core::Status register_file_tools(ToolRegistry& registry);

/// Register shell tools into `registry`:
///   * `shell.run` — run a command via `/bin/sh` (capability `shell`)
[[nodiscard]] core::Status register_shell_tools(ToolRegistry& registry);

/// Register search tools into `registry`:
///   * `file.glob` — find files by glob pattern (`**`, `*`, `?`)
///   * `file.grep` — search file contents with a regular expression
[[nodiscard]] core::Status register_search_tools(ToolRegistry& registry);

/// Register the todo tools into `registry`:
///   * `todo.write` — replace the session todo list
///   * `todo.read`  — read the session todo list
///
/// The two share a session-scoped store; `todo.write` also emits a
/// `todo.updated` event on the ambient bus.
[[nodiscard]] core::Status register_todo_tools(ToolRegistry& registry);

}  // namespace freecoder::plugin
