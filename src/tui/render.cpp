#include "freecoder/tui/render.hpp"

#include <algorithm>
#include <utility>

namespace freecoder::tui {
namespace {

/// Break `text` into chunks of at most `width` columns.
[[nodiscard]] std::vector<std::string> wrap(const std::string& text, int width) {
  std::vector<std::string> lines;
  if (width <= 0) {
    return lines;
  }
  if (text.empty()) {
    lines.emplace_back();
    return lines;
  }
  for (std::size_t start = 0; start < text.size(); start += static_cast<std::size_t>(width)) {
    lines.push_back(text.substr(start, static_cast<std::size_t>(width)));
  }
  return lines;
}

/// Truncate or pad `line` to exactly `width` columns.
[[nodiscard]] std::string pad(std::string line, int width) {
  if (static_cast<int>(line.size()) > width) {
    line.resize(static_cast<std::size_t>(width));
  } else {
    line.append(static_cast<std::size_t>(width) - line.size(), ' ');
  }
  return line;
}

}  // namespace

Frame render_frame(const TuiView& view, int width, int height) {
  width = std::max(width, 4);
  height = std::max(height, 4);
  const int content_rows = height - 3;

  std::vector<std::string> content;
  for (const auto& line : view.transcript) {
    for (auto& wrapped : wrap(line, width)) {
      content.push_back(std::move(wrapped));
    }
  }
  if (!view.streaming.empty()) {
    for (auto& wrapped : wrap("assistant: " + view.streaming, width)) {
      content.push_back(std::move(wrapped));
    }
  }

  // Show the tail of the transcript (auto-scroll to bottom).
  std::vector<std::string> visible;
  if (static_cast<int>(content.size()) > content_rows) {
    visible.assign(content.end() - content_rows, content.end());
  } else {
    visible = content;
  }
  while (static_cast<int>(visible.size()) < content_rows) {
    visible.emplace_back();
  }

  Frame frame;
  frame.lines.push_back(pad(view.title + (view.busy ? "  *" : ""), width));
  for (auto& line : visible) {
    frame.lines.push_back(pad(std::move(line), width));
  }
  frame.lines.push_back(pad(view.status, width));

  // Prompt line with horizontal scrolling so the cursor stays visible.
  const int avail = width - 2;
  std::size_t offset = 0;
  if (static_cast<int>(view.input.size()) > avail) {
    if (view.cursor + 1 > static_cast<std::size_t>(avail)) {
      offset = view.cursor + 1 - static_cast<std::size_t>(avail);
    }
    const std::size_t max_offset = view.input.size() - static_cast<std::size_t>(avail);
    offset = std::min(offset, max_offset);
  }
  std::string shown = view.input.substr(offset, static_cast<std::size_t>(avail));
  frame.lines.push_back(pad("> " + shown, width));

  frame.cursor_row = height - 1;
  frame.cursor_col = 2 + static_cast<int>(view.cursor - offset);
  frame.cursor_col = std::clamp(frame.cursor_col, 2, width - 1);
  return frame;
}

}  // namespace freecoder::tui