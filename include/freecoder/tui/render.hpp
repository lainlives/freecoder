#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "freecoder/tui/settings.hpp"

namespace freecoder::tui {

/// The data the renderer needs to draw one frame.
struct TuiView {
  std::string title;                    ///< Top bar.
  std::vector<std::string> transcript;  ///< Committed output lines.
  std::string streaming;                ///< Text streaming in right now.
  std::string status;                   ///< Status / hint bar.
  std::string input;                    ///< Current input line.
  std::size_t cursor = 0;               ///< Cursor index within `input`.
  bool busy = false;                    ///< A run is in progress.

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
};

/// A rendered frame: exactly `height` lines, each at most `width` columns, plus
/// the terminal cursor position.
struct Frame {
  std::vector<std::string> lines;
  int cursor_row = 0;
  int cursor_col = 0;
};

/// Render a view into a fixed-size frame. Pure; safe to test headlessly.
[[nodiscard]] Frame render_frame(const TuiView& view, int width, int height);

}  // namespace freecoder::tui