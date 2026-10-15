#pragma once

#include <atomic>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "freecoder/core/result.hpp"
#include "freecoder/mcp/transport.hpp"

namespace freecoder::mcp {

/// Identity reported by an MCP server during initialization.
struct McpServerInfo {
  std::string name;
  std::string version;
  std::string protocol_version;
  nlohmann::json capabilities = nlohmann::json::object();
};

/// A tool advertised by an MCP server.
struct McpToolInfo {
  std::string name;
  std::string description;
  nlohmann::json input_schema = nlohmann::json::object();
};

/// A client for a Model Context Protocol server.
class McpClient {
 public:
  McpClient(std::unique_ptr<McpTransport> transport, std::string client_name = "freecoder");
  ~McpClient();

  McpClient(const McpClient&) = delete;
  McpClient& operator=(const McpClient&) = delete;

  /// Perform the `initialize` handshake and send `notifications/initialized`.
  [[nodiscard]] core::Status initialize();

  /// Discover tools via `tools/list`.
  [[nodiscard]] core::Result<std::vector<McpToolInfo>> list_tools();

  /// Invoke a tool via `tools/call`; returns the raw result object.
  [[nodiscard]] core::Result<nlohmann::json> call_tool(std::string_view name,
                                                       const nlohmann::json& arguments);

  [[nodiscard]] const McpServerInfo& server_info() const noexcept { return server_info_; }
  [[nodiscard]] bool initialized() const noexcept { return initialized_; }

 private:
  [[nodiscard]] core::Result<nlohmann::json> rpc(std::string_view method, nlohmann::json params);

  std::unique_ptr<McpTransport> transport_;
  std::string client_name_;
  std::atomic<int> next_id_{1};
  McpServerInfo server_info_;
  bool initialized_ = false;
};

}  // namespace freecoder::mcp