#pragma once

#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string_view>

#include "freecoder/core/config.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/core/log.hpp"
#include "freecoder/core/result.hpp"
#include "freecoder/plugin/manager.hpp"
#include "freecoder/plugin/registry.hpp"

namespace freecoder::sdk {

/// Construction options for a `Client`.
struct ClientOptions {
  std::filesystem::path project_root = std::filesystem::current_path();
  std::optional<std::filesystem::path> plugin_dir{};
  bool load_plugins = true;
  core::Log::Level log_level = core::Log::Level::Info;
};

/// The high-level embedding surface for hosts and SDK consumers.
///
/// A `Client` wires together configuration, the event bus, the tool registry
/// and the plugin manager, and exposes a small, stable API for invoking tools.
/// It is the C++ analogue of the SDK `OpenCode` client object.
class Client {
 public:
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;
  Client(Client&&) = delete;
  Client& operator=(Client&&) = delete;

  /// Build a client. Returns an error if configuration cannot be loaded.
  [[nodiscard]] static core::Result<std::unique_ptr<Client>> create(ClientOptions options);

  ~Client();

  /// Load plugins and initialize them. Idempotent.
  core::Status start();

  /// Shut down plugins and release resources. Idempotent.
  core::Status stop();

  /// Invoke a registered tool by id.
  [[nodiscard]] core::Result<plugin::ToolResult> call_tool(std::string_view id,
                                                           const nlohmann::json& input);

  // -- Accessors -------------------------------------------------------------
  [[nodiscard]] core::EventBus& bus() noexcept;
  [[nodiscard]] plugin::ToolRegistry& tools() noexcept;
  [[nodiscard]] plugin::PluginManager& plugins() noexcept;
  [[nodiscard]] const core::Config& config() const noexcept;
  [[nodiscard]] bool running() const noexcept { return running_; }

 private:
  explicit Client(ClientOptions options);

  ClientOptions options_;
  core::Config config_;
  std::shared_ptr<core::EventBus> bus_;
  plugin::ToolRegistry tools_;
  std::unique_ptr<plugin::PluginManager> plugins_;
  bool running_ = false;
};

}  // namespace freecoder::sdk
