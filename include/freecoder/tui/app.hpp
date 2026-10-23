#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "freecoder/core/cancellation.hpp"
#include "freecoder/tui/render.hpp"
#include "freecoder/tui/settings.hpp"

namespace freecoder::tui {

/// The engine a TUI drives. Implemented locally (SDK) and remotely (server).
class Backend {
 public:
  Backend() = default;
  virtual ~Backend() = default;

  Backend(const Backend&) = delete;
  Backend& operator=(const Backend&) = delete;

  [[nodiscard]] virtual std::string describe() const = 0;
  [[nodiscard]] virtual std::vector<std::string> list_tools() = 0;
  [[nodiscard]] virtual std::vector<std::string> list_models() = 0;
  [[nodiscard]] virtual std::vector<std::string> list_todos() = 0;

  /// Human-readable list of the session's pinned context messages (`/pinned`).
  [[nodiscard]] virtual std::vector<std::string> list_pinned() = 0;

  /// Human-readable list of recent sessions, most recently active first, for
  /// the `/sessions` command.
  [[nodiscard]] virtual std::vector<std::string> list_sessions() = 0;

  /// Make `id` the active session (empty clears it, starting a fresh one on the
  /// next turn). Returns an empty string on success, or a human-readable error.
  virtual std::string select_session(const std::string& id) = 0;

  /// Settings exposed by the options menu (`/config`).
  [[nodiscard]] virtual std::vector<Setting> settings() = 0;

  /// Apply a setting value. Returns an empty string on success, or a
  /// human-readable error message.
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  virtual std::string set_setting(const std::string& key, std::string value) = 0;

  /// Persist the settings changed this session. Returns an empty string on
  /// success, or a human-readable error message.
  virtual std::string save_settings() = 0;

  /// Model ids available from the configured provider's source, for the model
  /// picker. Empty when the source cannot be reached.
  [[nodiscard]] virtual std::vector<std::string> list_provider_models() = 0;

  /// Run the agent for `prompt`. `on_delta` receives streamed assistant text.
  /// Returns styled transcript lines to append (diffs are colourised). Blocking;
  /// called on a worker thread. `cancellation` aborts the run cooperatively.
  virtual std::vector<StyledLine> run(const std::string& prompt,
                                      const std::function<void(const std::string&)>& on_delta,
                                      core::CancellationToken cancellation = {}) = 0;
};

/// An interactive terminal UI over a `Backend`.
class TuiApp {
 public:
  TuiApp(std::unique_ptr<Backend> backend, std::string title);
  ~TuiApp();

  TuiApp(const TuiApp&) = delete;
  TuiApp& operator=(const TuiApp&) = delete;

  /// Enter the UI loop. Returns a process exit code.
  [[nodiscard]] int run();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace freecoder::tui