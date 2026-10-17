#pragma once

#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string_view>
#include <vector>

#include "freecoder/agent/agent.hpp"
#include "freecoder/agent/message.hpp"
#include "freecoder/agent/model.hpp"
#include "freecoder/agent/session.hpp"
#include "freecoder/agent/transport.hpp"
#include "freecoder/core/config.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/core/log.hpp"
#include "freecoder/core/result.hpp"
#include "freecoder/core/scheduler.hpp"
#include "freecoder/mcp/client.hpp"
#include "freecoder/plugin/manager.hpp"
#include "freecoder/plugin/registry.hpp"

namespace freecoder::sdk {

/// The default on-disk session database: `~/.freecoder/sessions.db`.
///
/// Honors `$HOME`; falls back to `.freecoder/sessions.db` under the current
/// directory when `HOME` is unset.
[[nodiscard]] std::filesystem::path default_session_db_path();

/// Construction options for a `Client`.
struct ClientOptions {
  std::filesystem::path project_root = std::filesystem::current_path();
  std::optional<std::filesystem::path> plugin_dir{};
  std::optional<std::filesystem::path> session_db{};  ///< Override the session database file.
  /// Persist sessions to disk. When true (the default) sessions are recorded to
  /// `session_db` if set, otherwise to `~/.freecoder/sessions.db`. Set false for
  /// ephemeral, in-memory sessions.
  bool persist_sessions = true;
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
  [[nodiscard]] core::Result<plugin::ToolResult> call_tool(
      std::string_view id, const nlohmann::json& input, core::CancellationToken cancellation = {});

  /// Run an agent loop over this client's tools and configuration.
  ///
  /// A session is created automatically (and `config.session_id` filled in) if
  /// the caller does not supply one.
  [[nodiscard]] core::Result<agent::AgentRun> run_agent(agent::ModelProvider& model,
                                                        std::vector<agent::Message> initial,
                                                        agent::AgentConfig config,
                                                        core::CancellationToken cancellation = {});

  /// Continue an existing session with a new user turn. The prior conversation
  /// is loaded from the session store so the model sees earlier context.
  [[nodiscard]] core::Result<agent::AgentRun> continue_session(
      agent::ModelProvider& model, const std::string& session_id, std::string prompt,
      agent::AgentConfig config, core::CancellationToken cancellation = {});

  /// The client's session store, creating it on first use if necessary.
  /// Returns null only if the store cannot be created; prefer
  /// `ensure_session_store()` when the error matters.
  [[nodiscard]] agent::SessionStore* session_store() {
    if (!session_) {
      (void)ensure_session_store();
    }
    return session_.get();
  }

  // -- Accessors -------------------------------------------------------------
  [[nodiscard]] core::EventBus& bus() noexcept;
  [[nodiscard]] std::shared_ptr<core::EventBus> bus_ptr() const noexcept { return bus_; }
  [[nodiscard]] plugin::ToolRegistry& tools() noexcept;
  [[nodiscard]] plugin::PluginManager& plugins() noexcept;
  [[nodiscard]] const core::Config& config() const noexcept;
  [[nodiscard]] bool running() const noexcept { return running_; }

  /// Deep-merge an overlay into the live configuration (later values win).
  /// Does not reload plugins; used by interactive hosts to change model,
  /// provider and sampling settings at runtime.
  void merge_config(const nlohmann::json& overlay);

  /// Persist the given dotted config keys into the project config file
  /// (`freecoder.json`/`.jsonc` in the project root; `freecoder.jsonc` is
  /// created when none exists). Existing file content is preserved. Returns
  /// the path written via `written`.
  core::Status persist_config(const std::vector<std::string>& keys,
                              std::filesystem::path* written = nullptr);

  /// Ensure the session store exists. Idempotent.
  core::Status ensure_session_store();

  /// Connect to MCP servers declared under `mcp.servers` and register their
  /// tools. Servers that fail to start are logged and skipped.
  core::Status load_mcp_servers();

 private:
  explicit Client(ClientOptions options);

  ClientOptions options_;
  core::Config config_;
  std::shared_ptr<core::EventBus> bus_;
  plugin::ToolRegistry tools_;
  std::unique_ptr<plugin::PluginManager> plugins_;
  std::unique_ptr<core::Scheduler> scheduler_;
  std::unique_ptr<agent::SessionStore> session_;
  std::unique_ptr<agent::HttpClient> mcp_http_;
  std::vector<std::unique_ptr<mcp::McpClient>> mcp_clients_;
  bool running_ = false;
};

}  // namespace freecoder::sdk
