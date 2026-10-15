#pragma once

#include <memory>
#include <string_view>

#include "freecoder/tui/keys.hpp"
#include "freecoder/tui/render.hpp"

namespace freecoder::tui {

/// Raw terminal control (POSIX). Enters raw mode + the alternate screen buffer
/// on `open`, and restores the previous state on `close`/destruction.
class Terminal {
 public:
  struct Size {
    int width = 80;
    int height = 24;
  };

  Terminal();
  ~Terminal();

  Terminal(const Terminal&) = delete;
  Terminal& operator=(const Terminal&) = delete;

  /// Put the terminal into raw mode and switch to the alternate screen.
  /// Returns false when stdin/stdout are not a TTY.
  [[nodiscard]] bool open();
  void close();

  [[nodiscard]] bool is_open() const noexcept;
  [[nodiscard]] Size size() const;

  /// Read one key, waiting up to `timeout_ms` (returns `KeyType::None` on
  /// timeout). Escape sequences are assembled with a short look-ahead.
  [[nodiscard]] Key read_key(int timeout_ms);

  /// Write raw bytes (ANSI sequences included).
  void write(std::string_view data);

  /// Draw a frame at the top-left, clearing each line, then place the cursor.
  void draw(const Frame& frame);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace freecoder::tui