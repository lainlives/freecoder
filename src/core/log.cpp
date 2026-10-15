#include "freecoder/core/log.hpp"

#include <spdlog/sinks/stdout_color_sinks.h>

#include <memory>
#include <string>

namespace freecoder::core {

std::shared_ptr<spdlog::logger>& Log::handle() {
  static std::shared_ptr<spdlog::logger> logger;
  return logger;
}

spdlog::level::level_enum Log::to_spdlog(Level level) noexcept {
  switch (level) {
    case Level::Trace:
      return spdlog::level::trace;
    case Level::Debug:
      return spdlog::level::debug;
    case Level::Info:
      return spdlog::level::info;
    case Level::Warn:
      return spdlog::level::warn;
    case Level::Error:
      return spdlog::level::err;
    case Level::Critical:
      return spdlog::level::critical;
  }
  return spdlog::level::info;
}

void Log::init(std::string_view app_name, Level level) {
  if (!handle()) {
    auto sink = std::make_shared<spdlog::sinks::stderr_color_sink_mt>();
    auto logger = std::make_shared<spdlog::logger>(std::string(app_name), sink);
    logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] %v");
    logger->flush_on(spdlog::level::err);
    handle() = std::move(logger);
    spdlog::register_logger(handle());
  }
  set_level(level);
}

void Log::set_level(Level level) {
  if (!handle()) {
    init("freecoder", level);
    return;
  }
  handle()->set_level(to_spdlog(level));
  spdlog::set_level(to_spdlog(level));
}

Log::Level Log::level() noexcept {
  auto& logger = handle();
  if (!logger) {
    return Level::Info;
  }
  switch (logger->level()) {
    case spdlog::level::trace:
      return Level::Trace;
    case spdlog::level::debug:
      return Level::Debug;
    case spdlog::level::info:
      return Level::Info;
    case spdlog::level::warn:
      return Level::Warn;
    case spdlog::level::err:
      return Level::Error;
    default:
      return Level::Critical;
  }
}

std::shared_ptr<spdlog::logger> Log::logger() {
  // Lazily initialize so logging is always safe, even before Log::init runs.
  if (!handle()) {
    init("freecoder", Level::Info);
  }
  return handle();
}

}  // namespace freecoder::core
