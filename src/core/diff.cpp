#include "freecoder/core/diff.hpp"

#include <algorithm>
#include <sstream>

namespace freecoder::core {
namespace {

/// Split `text` into lines, dropping a single trailing empty line produced by a
/// final newline (so "a\nb\n" and "a\nb" both yield {"a", "b"}).
[[nodiscard]] std::vector<std::string> split_lines(std::string_view text) {
  std::vector<std::string> lines;
  if (text.empty()) {
    return lines;
  }
  std::size_t start = 0;
  while (start < text.size()) {
    const auto pos = text.find('\n', start);
    if (pos == std::string_view::npos) {
      lines.emplace_back(text.substr(start));
      break;
    }
    lines.emplace_back(text.substr(start, pos - start));
    start = pos + 1;
  }
  return lines;
}

constexpr std::size_t kMaxLcsCells = 4'000'000;

/// LCS-based line diff. Falls back to whole-file replacement for huge inputs.
[[nodiscard]] std::vector<DiffLine> lcs_diff(const std::vector<std::string>& old_lines,
                                             const std::vector<std::string>& new_lines) {
  const std::size_t n = old_lines.size();
  const std::size_t m = new_lines.size();

  if ((n + 1) * (m + 1) > kMaxLcsCells) {
    std::vector<DiffLine> lines;
    for (const auto& line : old_lines) {
      lines.push_back({DiffKind::Removed, line});
    }
    for (const auto& line : new_lines) {
      lines.push_back({DiffKind::Added, line});
    }
    return lines;
  }

  std::vector<int> table((n + 1) * (m + 1), 0);
  const auto at = [&](std::size_t i, std::size_t j) -> int& { return table[i * (m + 1) + j]; };
  for (std::size_t i = 1; i <= n; ++i) {
    for (std::size_t j = 1; j <= m; ++j) {
      if (old_lines[i - 1] == new_lines[j - 1]) {
        at(i, j) = at(i - 1, j - 1) + 1;
      } else {
        at(i, j) = std::max(at(i - 1, j), at(i, j - 1));
      }
    }
  }

  std::vector<DiffLine> reversed;
  std::size_t i = n;
  std::size_t j = m;
  while (i > 0 && j > 0) {
    if (old_lines[i - 1] == new_lines[j - 1]) {
      reversed.push_back({DiffKind::Context, old_lines[i - 1]});
      --i;
      --j;
    } else if (at(i - 1, j) >= at(i, j - 1)) {
      reversed.push_back({DiffKind::Removed, old_lines[i - 1]});
      --i;
    } else {
      reversed.push_back({DiffKind::Added, new_lines[j - 1]});
      --j;
    }
  }
  while (i > 0) {
    reversed.push_back({DiffKind::Removed, old_lines[--i]});
  }
  while (j > 0) {
    reversed.push_back({DiffKind::Added, new_lines[--j]});
  }
  std::reverse(reversed.begin(), reversed.end());
  return reversed;
}

}  // namespace

std::vector<DiffLine> diff_lines(std::string_view old_text, std::string_view new_text) {
  return lcs_diff(split_lines(old_text), split_lines(new_text));
}

DiffStats diff_stats(const std::vector<DiffLine>& lines) {
  DiffStats stats;
  for (const auto& line : lines) {
    if (line.kind == DiffKind::Added) {
      ++stats.added;
    } else if (line.kind == DiffKind::Removed) {
      ++stats.removed;
    }
  }
  return stats;
}

std::string unified_diff(std::string_view old_text, std::string_view new_text,
                         std::string_view path, std::size_t context) {
  const auto lines = diff_lines(old_text, new_text);
  if (diff_stats(lines).added == 0 && diff_stats(lines).removed == 0) {
    return {};
  }

  // Group changes into hunks separated by more than `2*context` unchanged lines.
  std::vector<std::size_t> changes;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    if (lines[i].kind != DiffKind::Context) {
      changes.push_back(i);
    }
  }

  std::ostringstream out;
  std::string_view label = path;
  if (label.starts_with('/')) {
    label.remove_prefix(1);
  }
  out << "--- a/" << label << "\n+++ b/" << label << "\n";

  std::size_t index = 0;
  while (index < changes.size()) {
    const std::size_t first = changes[index];
    std::size_t last = first;
    std::size_t next = index + 1;
    while (next < changes.size() && changes[next] <= last + 2 * context + 1) {
      last = changes[next];
      ++next;
    }
    const std::size_t begin = first > context ? first - context : 0;
    const std::size_t end = std::min(last + context + 1, lines.size());

    std::size_t old_start = 1;
    std::size_t new_start = 1;
    for (std::size_t i = 0; i < begin; ++i) {
      if (lines[i].kind != DiffKind::Added) {
        ++old_start;
      }
      if (lines[i].kind != DiffKind::Removed) {
        ++new_start;
      }
    }
    std::size_t old_count = 0;
    std::size_t new_count = 0;
    for (std::size_t i = begin; i < end; ++i) {
      if (lines[i].kind != DiffKind::Added) {
        ++old_count;
      }
      if (lines[i].kind != DiffKind::Removed) {
        ++new_count;
      }
    }
    out << "@@ -" << old_start << "," << old_count << " +" << new_start << "," << new_count
        << " @@\n";
    for (std::size_t i = begin; i < end; ++i) {
      switch (lines[i].kind) {
        case DiffKind::Added:
          out << "+" << lines[i].text << "\n";
          break;
        case DiffKind::Removed:
          out << "-" << lines[i].text << "\n";
          break;
        case DiffKind::Context:
          out << " " << lines[i].text << "\n";
          break;
      }
    }
    index = next;
  }
  return out.str();
}

}  // namespace freecoder::core
