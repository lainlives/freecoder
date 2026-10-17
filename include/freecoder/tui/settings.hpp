#pragma once

#include <string>
#include <vector>

namespace freecoder::tui {

/// The editing semantics of a setting.
enum class SettingKind {
  Text,     ///< Free-form string.
  Integer,  ///< Whole number.
  Decimal,  ///< Floating-point number.
  Boolean,  ///< true/false toggle.
  Enum,     ///< One of a fixed set of `options`.
};

/// One editable setting, keyed by its dotted config path.
struct Setting {
  std::string key;    ///< Config path, e.g. "model.temperature".
  std::string label;  ///< Human-readable label.
  std::string value;  ///< Current value rendered as text.
  SettingKind kind = SettingKind::Text;
  std::vector<std::string> options;  ///< Choices for `Enum`.
  std::string help;                  ///< One-line description.
  bool masked = false;               ///< Hide the value (secrets).

  /// True when the value is changed by cycling rather than typing.
  [[nodiscard]] bool cycles() const noexcept {
    return kind == SettingKind::Boolean || kind == SettingKind::Enum;
  }
};

/// The next value when cycling a boolean or enum setting (wraps around).
/// Returns `value` unchanged for typed kinds.
[[nodiscard]] inline std::string next_value(const Setting& setting) {
  if (setting.kind == SettingKind::Boolean) {
    return setting.value == "true" ? "false" : "true";
  }
  if (setting.kind != SettingKind::Enum || setting.options.empty()) {
    return setting.value;
  }
  for (std::size_t i = 0; i < setting.options.size(); ++i) {
    if (setting.options[i] == setting.value) {
      return setting.options[(i + 1) % setting.options.size()];
    }
  }
  return setting.options.front();
}

/// The previous value when cycling a boolean or enum setting (wraps around).
/// Returns `value` unchanged for typed kinds.
[[nodiscard]] inline std::string prev_value(const Setting& setting) {
  if (setting.kind == SettingKind::Boolean) {
    return setting.value == "true" ? "false" : "true";
  }
  if (setting.kind != SettingKind::Enum || setting.options.empty()) {
    return setting.value;
  }
  for (std::size_t i = 0; i < setting.options.size(); ++i) {
    if (setting.options[i] == setting.value) {
      return setting.options[(i + setting.options.size() - 1) % setting.options.size()];
    }
  }
  return setting.options.back();
}

}  // namespace freecoder::tui
