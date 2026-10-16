#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace freecoder::core {

/// Classification of a line in a textual diff.
enum class DiffKind {
  Context,  ///< Unchanged line.
  Added,    ///< Line present only in the new text.
  Removed,  ///< Line present only in the old text.
};

/// One line of a diff.
struct DiffLine {
  DiffKind kind = DiffKind::Context;
  std::string text;  ///< Line content (no trailing newline).
};

/// Added/removed line counts for a diff.
struct DiffStats {
  std::size_t added = 0;
  std::size_t removed = 0;
};

/// Compute a line-level diff of `old_text` against `new_text`.
///
/// Uses a longest-common-subsequence over lines; very large inputs fall back to
/// a whole-file replacement to bound memory use. Trailing newlines are ignored
/// when splitting, so a file that only gained a final newline reports no diff.
[[nodiscard]] std::vector<DiffLine> diff_lines(std::string_view old_text,
                                               std::string_view new_text);

/// Count added and removed lines in a diff.
[[nodiscard]] DiffStats diff_stats(const std::vector<DiffLine>& lines);

/// Render a unified diff (`--- a/path`, `+++ b/path`, `@@ … @@`). `context` is
/// the number of unchanged lines kept around each change, and `path` labels the
/// hunk headers. Returns an empty string when there is no difference.
[[nodiscard]] std::string unified_diff(std::string_view old_text, std::string_view new_text,
                                       std::string_view path, std::size_t context = 3);

}  // namespace freecoder::core
