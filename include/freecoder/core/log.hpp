#pragma once

#include <spdlog/spdlog.h>

#include <memory>
#include <string>
#include <string_view>

namespace freecoder::core {

/// Process-wide logging facade.
///
/// Wraps spdlog so the rest of the codebase never includes spdlog directly and
/// the backend can be swapped (e.g. to a ring buffer for the TUI) without
/// touching call sites.
class Log {
 public:
  enum class Level { Trace, Debug, Info, Warn, Error, Critical };

  /// Initialize the default stderr logger. Safe to call more than once.
  static void init(std::string_view app_name, Level level = Level::Info);

  /// Override the global level after initialization.
  static void set_level(Level level);

  [[nodiscard]] static Level level() noexcept;

  /// Access the underlying logger (for adapters that need it).
  [[nodiscard]] static std::shared_ptr<spdlog::logger> logger();

  [[nodiscard]] static spdlog::level::level_enum to_spdlog(Level level) noexcept;

 private:
  static std::shared_ptr<spdlog::logger>& handle();
};

}  // namespace freecoder::core
