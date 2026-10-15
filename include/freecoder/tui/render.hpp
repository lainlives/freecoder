#pragma once

#include <cstddef>
#include <string>
#include <vector>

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