#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "freecoder/tui/settings.hpp"

namespace freecoder::tui {

/// A render style the terminal maps onto ANSI attributes.
enum class LineStyle {
  Plain,      ///< Default foreground.
  Added,      ///< Green (diff additions).
  Removed,    ///< Red (diff deletions).
  Dim,        ///< Faint (secondary text).
  Header,     ///< Bold (diff/hunk headers).
  User,       ///< Bold cyan (user prompts).
  Assistant,  ///< Cyan (assistant responses).
  Tool,       ///< Yellow (tool invocations and details).
  Error,      ///< Bold red (errors and failures).
  Success,    ///< Bold green (completed status and successes).
  Highlight,  ///< Bold white / inverted (selected items / highlights).
};

/// A line of text with an associated style.
struct StyledLine {
  std::string text;
  LineStyle style = LineStyle::Plain;

  StyledLine() = default;
  // NOLINTNEXTLINE(google-explicit-constructor)
  StyledLine(std::string value, LineStyle line_style = LineStyle::Plain)
      : text(std::move(value)), style(line_style) {}
  StyledLine(const char* value, LineStyle line_style = LineStyle::Plain)
      : text(value), style(line_style) {}
};

/// The data the renderer needs to draw one frame.
struct TuiView {
  std::string title;                   ///< Top bar.
  std::vector<StyledLine> transcript;  ///< Committed output lines.
  std::string streaming;               ///< Text streaming in right now.
  std::string status;                  ///< Status / hint bar.
  std::string input;                   ///< Current input line.
  std::size_t cursor = 0;              ///< Cursor index within `input`.
  bool busy = false;                   ///< A run is in progress.
  std::string busy_indicator;          ///< Optional animated spinner or indicator.
  std::size_t scroll_offset = 0;       ///< Rows scrolled up from transcript bottom.

  // Options overlay.
  bool options_open = false;      ///< Draw the settings list instead of the transcript.
  std::vector<Setting> settings;  ///< Settings to list when open.
  std::size_t selected = 0;       ///< Highlighted setting.
  bool editing = false;           ///< Editing the selected setting's value.
  std::string edit_input;         ///< Value buffer while editing.
  std::size_t edit_cursor = 0;    ///< Cursor within `edit_input`.

  // Model picker submenu.
  bool picker_open = false;               ///< Draw the model list.
  std::vector<std::string> picker_items;  ///< Candidate model ids.
  std::size_t picker_selected = 0;        ///< Highlighted model.
  std::string picker_title;               ///< Header for the picker, e.g. "Model (openrouter)".
  std::string picker_filter;              ///< Active search/filter string.
};

/// A rendered frame: exactly `height` lines, each at most `width` columns, plus
/// the terminal cursor position. `styles` is parallel to `lines`.
struct Frame {
  std::vector<std::string> lines;
  std::vector<LineStyle> styles;
  int cursor_row = 0;
  int cursor_col = 0;
};

/// Render a view into a fixed-size frame. Pure; safe to test headlessly.
[[nodiscard]] Frame render_frame(const TuiView& view, int width, int height);

/// Convert a unified-diff string into styled lines (green additions, red
/// deletions, bold headers). Pure; used by the TUI to display file edits.
[[nodiscard]] std::vector<StyledLine> render_diff(std::string_view diff_text);

}  // namespace freecoder::tui
