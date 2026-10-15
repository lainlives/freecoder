#pragma once

#include <string>
#include <string_view>

namespace freecoder::tui {

/// A decoded terminal key press.
enum class KeyType {
  None,  ///< No key ready (timeout).
  Char,  ///< A printable character (see `Key::ch`).
  Enter,
  Backspace,
  Delete,
  Left,
  Right,
  Up,
  Down,
  Home,
  End,
  Tab,
  Escape,
  CtrlC,
  CtrlD,
  CtrlL,
  CtrlO,
  CtrlS,
  Unknown,
};

struct Key {
  KeyType type = KeyType::None;
  char ch = '\0';

  [[nodiscard]] bool operator==(const Key& other) const noexcept {
    return type == other.type && ch == other.ch;
  }
};

/// Decode one complete key sequence. `raw` is one byte for ordinary keys, or a
/// full escape sequence (starting with ESC) for special keys.
[[nodiscard]] inline Key decode_key(std::string_view raw) {
  if (raw.empty()) {
    return {KeyType::None, 0};
  }
  if (raw.size() == 1) {
    const char c = raw[0];
    switch (c) {
      case '\r':
      case '\n':
        return {KeyType::Enter, 0};
      case 0x7f:
      case '\b':
        return {KeyType::Backspace, 0};
      case '\t':
        return {KeyType::Tab, 0};
      case 0x03:
        return {KeyType::CtrlC, 0};
      case 0x04:
        return {KeyType::CtrlD, 0};
      case 0x0c:
        return {KeyType::CtrlL, 0};
      case 0x0f:
        return {KeyType::CtrlO, 0};
      case 0x13:
        return {KeyType::CtrlS, 0};
      case 0x1b:
        return {KeyType::Escape, 0};
      default:
        break;
    }
    const auto uch = static_cast<unsigned char>(c);
    if (uch >= 0x20) {
      return {KeyType::Char, c};
    }
    return {KeyType::Unknown, 0};
  }

  // Escape sequences.
  if (raw == "\x1b[A" || raw == "\x1bOA") {
    return {KeyType::Up, 0};
  }
  if (raw == "\x1b[B" || raw == "\x1bOB") {
    return {KeyType::Down, 0};
  }
  if (raw == "\x1b[C" || raw == "\x1bOC") {
    return {KeyType::Right, 0};
  }
  if (raw == "\x1b[D" || raw == "\x1bOD") {
    return {KeyType::Left, 0};
  }
  if (raw == "\x1b[H" || raw == "\x1bOH" || raw == "\x1b[1~") {
    return {KeyType::Home, 0};
  }
  if (raw == "\x1b[F" || raw == "\x1bOF" || raw == "\x1b[4~") {
    return {KeyType::End, 0};
  }
  if (raw == "\x1b[3~") {
    return {KeyType::Delete, 0};
  }
  if (raw == "\x1b") {
    return {KeyType::Escape, 0};
  }
  return {KeyType::Unknown, 0};
}

}  // namespace freecoder::tui