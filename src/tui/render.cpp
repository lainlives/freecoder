#include "freecoder/tui/render.hpp"

#include <algorithm>
#include <string_view>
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

/// Wrap a styled line into `width`-column chunks, preserving the style.
[[nodiscard]] std::vector<StyledLine> wrap_styled(const StyledLine& line, int width) {
  std::vector<StyledLine> wrapped;
  for (auto& chunk : wrap(line.text, width)) {
    wrapped.emplace_back(std::move(chunk), line.style);
  }
  return wrapped;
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

constexpr std::size_t kLabelColumn = 22;

/// One row of the options menu.
[[nodiscard]] std::string setting_line(const Setting& setting, bool selected) {
  std::string line = selected ? "> " : "  ";
  line += setting.label;
  if (line.size() < kLabelColumn) {
    line.append(kLabelColumn - line.size(), ' ');
  }
  if (setting.masked && !setting.value.empty()) {
    line += "********";
  } else if (setting.value.empty()) {
    line += "(unset)";
  } else {
    line += setting.value;
  }
  return line;
}

}  // namespace

std::vector<StyledLine> render_diff(std::string_view diff_text) {
  std::vector<StyledLine> lines;
  std::size_t start = 0;
  while (start < diff_text.size()) {
    const auto pos = diff_text.find('\n', start);
    const auto end = pos == std::string_view::npos ? diff_text.size() : pos;
    const std::string_view raw = diff_text.substr(start, end - start);
    LineStyle style = LineStyle::Plain;
    if (raw.starts_with("+++") || raw.starts_with("---") || raw.starts_with("@@")) {
      style = LineStyle::Header;
    } else if (raw.starts_with("+")) {
      style = LineStyle::Added;
    } else if (raw.starts_with("-")) {
      style = LineStyle::Removed;
    }
    lines.emplace_back(std::string(raw), style);
    if (pos == std::string_view::npos) {
      break;
    }
    start = pos + 1;
  }
  return lines;
}

Frame render_frame(const TuiView& view, int width, int height) {
  width = std::max(width, 4);
  height = std::max(height, 4);
  const int content_rows = height - 3;
  const bool list_view = view.options_open || view.picker_open;

  std::vector<StyledLine> content;
  if (view.picker_open) {
    if (view.picker_items.empty()) {
      content.emplace_back("(no models found)");
    } else {
      for (std::size_t i = 0; i < view.picker_items.size(); ++i) {
        content.emplace_back((i == view.picker_selected ? "> " : "  ") + view.picker_items[i]);
      }
    }
  } else if (view.options_open) {
    if (view.settings.empty()) {
      content.emplace_back("(no settings)");
    } else {
      for (std::size_t i = 0; i < view.settings.size(); ++i) {
        content.emplace_back(setting_line(view.settings[i], i == view.selected));
      }
    }
  } else {
    for (const auto& line : view.transcript) {
      for (auto& wrapped : wrap_styled(line, width)) {
        content.push_back(std::move(wrapped));
      }
    }
    if (!view.streaming.empty()) {
      for (auto& wrapped : wrap("assistant: " + view.streaming, width)) {
        content.emplace_back(std::move(wrapped), LineStyle::Assistant);
      }
    }
  }

  // Pick the visible window: lists scroll to keep the selection in view; the
  // transcript auto-scrolls to the tail or respects scroll_offset.
  std::vector<StyledLine> visible;
  if (list_view && content_rows > 0) {
    const std::size_t anchor = view.picker_open ? view.picker_selected : view.selected;
    const auto rows = static_cast<std::size_t>(content_rows);
    std::size_t start = 0;
    if (content.size() > rows) {
      if (anchor >= rows) {
        start = anchor - rows + 1;
      }
      start = std::min(start, content.size() - rows);
    }
    for (std::size_t i = start; i < content.size() && visible.size() < rows; ++i) {
      visible.push_back(content[i]);
    }
  } else if (static_cast<int>(content.size()) > content_rows) {
    const std::size_t max_scroll = content.size() - static_cast<std::size_t>(content_rows);
    const std::size_t offset = std::min(view.scroll_offset, max_scroll);
    const std::size_t start = max_scroll - offset;
    const auto first = content.begin() + static_cast<std::ptrdiff_t>(start);
    const auto last = first + static_cast<std::ptrdiff_t>(content_rows);
    visible.assign(first, last);
  } else {
    visible = content;
  }
  while (static_cast<int>(visible.size()) < content_rows) {
    visible.emplace_back();
  }

  Frame frame;
  std::string title = view.title + (view.busy ? "  *" : "");
  if (view.busy && !view.busy_indicator.empty()) {
    title += " " + view.busy_indicator;
  }
  if (view.picker_open) {
    title += "  [Models]";
  } else if (view.options_open) {
    title += "  [Options]";
  }
  frame.lines.push_back(pad(std::move(title), width));
  frame.styles.push_back(LineStyle::Header);
  for (auto& line : visible) {
    frame.lines.push_back(pad(std::move(line.text), width));
    frame.styles.push_back(line.style);
  }

  std::string status = view.status;
  if (view.picker_open) {
    status = view.picker_title;
    if (!view.picker_filter.empty()) {
      status += "  [filter: " + view.picker_filter + "]";
    }
    if (!view.picker_items.empty()) {
      status += "  (" + std::to_string(view.picker_selected + 1) + "/" +
                std::to_string(view.picker_items.size()) + ")";
    }
  } else if (view.options_open) {
    if (view.editing) {
      status = "editing " + view.settings[view.selected].label + " - Enter apply, Esc cancel";
    } else if (!view.settings.empty() && view.selected < view.settings.size()) {
      status = view.settings[view.selected].help;
    }
  } else if (view.scroll_offset > 0 && static_cast<int>(content.size()) > content_rows) {
    const std::size_t max_scroll = content.size() - static_cast<std::size_t>(content_rows);
    const std::size_t offset = std::min(view.scroll_offset, max_scroll);
    status = "[↑ " + std::to_string(offset) + " lines - PgDn/End bottom]  " + status;
  }
  frame.lines.push_back(pad(std::move(status), width));
  frame.styles.push_back(LineStyle::Dim);

  // Bottom line: the overflow hint when browsing lists, otherwise the prompt.
  if (view.picker_open) {
    frame.lines.push_back(
        pad("Type to filter - Up/Down select - Enter choose - Esc cancel", width));
    frame.styles.push_back(LineStyle::Dim);
    frame.cursor_row = height - 1;
    frame.cursor_col = 0;
    return frame;
  }
  if (view.options_open && !view.editing) {
    frame.lines.push_back(
        pad("Up/Down select - Left/Right cycle - Enter edit - Ctrl-S save - Esc close", width));
    frame.styles.push_back(LineStyle::Dim);
    frame.cursor_row = height - 1;
    frame.cursor_col = 0;
    return frame;
  }

  const std::string& text = view.editing ? view.edit_input : view.input;
  const std::size_t cursor = view.editing ? view.edit_cursor : view.cursor;
  const int avail = width - 2;
  std::size_t offset = 0;
  if (static_cast<int>(text.size()) > avail) {
    if (cursor + 1 > static_cast<std::size_t>(avail)) {
      offset = cursor + 1 - static_cast<std::size_t>(avail);
    }
    offset = std::min(offset, text.size() - static_cast<std::size_t>(avail));
  }
  std::string shown = text.substr(offset, static_cast<std::size_t>(avail));
  frame.lines.push_back(pad("> " + shown, width));
  frame.styles.push_back(LineStyle::Plain);

  frame.cursor_row = height - 1;
  frame.cursor_col = 2 + static_cast<int>(cursor - offset);
  frame.cursor_col = std::clamp(frame.cursor_col, 2, width - 1);
  return frame;
}

}  // namespace freecoder::tui
