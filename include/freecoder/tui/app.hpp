#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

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

  /// Run the agent for `prompt`. `on_delta` receives streamed assistant text.
  /// Returns transcript lines to append. Blocking; called on a worker thread.
  virtual std::vector<std::string> run(const std::string& prompt,
                                       const std::function<void(const std::string&)>& on_delta) = 0;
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