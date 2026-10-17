#pragma once

#include <chrono>
#include <functional>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

#include "freecoder/agent/transport.hpp"
#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::server {

/// A client for a freecoder HTTP server, used by the CLI in `--server` mode.
class Client {
 public:
  Client(std::string base_url, agent::HttpClient& http,
         std::chrono::milliseconds timeout = std::chrono::milliseconds{30000});

  [[nodiscard]] core::Result<nlohmann::json> health();
  [[nodiscard]] core::Result<nlohmann::json> list_tools();
  [[nodiscard]] core::Result<nlohmann::json> list_models();
  [[nodiscard]] core::Result<nlohmann::json> get_config();
  [[nodiscard]] core::Result<nlohmann::json> invoke_tool(std::string_view id,
                                                         const nlohmann::json& input);
  [[nodiscard]] core::Result<nlohmann::json> run_agent(const nlohmann::json& request,
                                                       core::CancellationToken cancellation = {});
  [[nodiscard]] core::Result<nlohmann::json> create_session(
      const nlohmann::json& metadata = nlohmann::json::object());
  [[nodiscard]] core::Result<nlohmann::json> list_sessions();
  [[nodiscard]] core::Result<nlohmann::json> session_messages(std::string_view id);
  [[nodiscard]] core::Result<nlohmann::json> session_events(std::string_view id);

  /// Stream live events. `on_event` returns `false` to stop early. Blocks until
  /// the stream ends or `cancellation` fires.
  core::Status subscribe_events(const std::function<bool(const nlohmann::json&)>& on_event,
                                std::string_view topic = "*",
                                core::CancellationToken cancellation = {});

  [[nodiscard]] const std::string& base_url() const noexcept { return base_url_; }

  /// Set the bearer token sent on every request (empty disables auth).
  void set_token(std::string token) { token_ = std::move(token); }

 private:
  [[nodiscard]] core::Result<nlohmann::json> request(std::string_view method, std::string_view path,
                                                     const nlohmann::json* body,
                                                     core::CancellationToken cancellation = {});

  std::string base_url_;
  agent::HttpClient& http_;
  std::chrono::milliseconds timeout_;
  std::string token_;
};

}  // namespace freecoder::server