#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace freecoder::tui {

/// A single-line text editor with a cursor and command history.
///
/// Pure state manipulation (no terminal I/O), so it is fully unit-testable.
class LineEditor {
 public:
  void insert(char ch);
  void backspace();
  void delete_forward();
  void move_left();
  void move_right();
  void move_home();
  void move_end();
  void move_word_left();
  void move_word_right();
  void delete_word_back();
  void delete_word_forward();
  void kill_to_end();
  void kill_to_start();

  /// Replace the current line with the previous history entry.
  void history_prev();
  /// Replace the current line with the next history entry (or the draft).
  void history_next();

  void set_text(std::string text);
  void clear();

  /// Append a non-empty, non-duplicate line to history and reset the index.
  void add_history(std::string line);

  [[nodiscard]] const std::string& text() const noexcept { return text_; }
  [[nodiscard]] std::size_t cursor() const noexcept { return cursor_; }
  [[nodiscard]] const std::vector<std::string>& history() const noexcept { return history_; }

 private:
  std::string text_;
  std::size_t cursor_ = 0;
  std::vector<std::string> history_;
  std::size_t history_index_ = 0;  // history_.size() == editing current draft
  std::string draft_;
};

}  // namespace freecoder::tui