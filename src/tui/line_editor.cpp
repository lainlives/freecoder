#include "freecoder/tui/line_editor.hpp"

#include <utility>

namespace freecoder::tui {

void LineEditor::insert(char ch) {
  text_.insert(cursor_, 1, ch);
  ++cursor_;
}

void LineEditor::backspace() {
  if (cursor_ > 0) {
    text_.erase(cursor_ - 1, 1);
    --cursor_;
  }
}

void LineEditor::delete_forward() {
  if (cursor_ < text_.size()) {
    text_.erase(cursor_, 1);
  }
}

void LineEditor::move_left() {
  if (cursor_ > 0) {
    --cursor_;
  }
}

void LineEditor::move_right() {
  if (cursor_ < text_.size()) {
    ++cursor_;
  }
}

void LineEditor::move_home() {
  cursor_ = 0;
}

void LineEditor::move_end() {
  cursor_ = text_.size();
}

void LineEditor::history_prev() {
  if (history_.empty()) {
    return;
  }
  if (history_index_ == history_.size()) {
    draft_ = text_;
  }
  if (history_index_ > 0) {
    --history_index_;
  }
  text_ = history_[history_index_];
  cursor_ = text_.size();
}

void LineEditor::history_next() {
  if (history_.empty() || history_index_ >= history_.size()) {
    return;
  }
  ++history_index_;
  text_ = history_index_ == history_.size() ? draft_ : history_[history_index_];
  cursor_ = text_.size();
}

void LineEditor::set_text(std::string text) {
  text_ = std::move(text);
  cursor_ = text_.size();
}

void LineEditor::clear() {
  text_.clear();
  cursor_ = 0;
}

void LineEditor::add_history(std::string line) {
  if (!line.empty() && (history_.empty() || history_.back() != line)) {
    history_.push_back(std::move(line));
  }
  history_index_ = history_.size();
  draft_.clear();
}

}  // namespace freecoder::tui