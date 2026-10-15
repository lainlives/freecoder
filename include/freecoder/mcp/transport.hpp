#pragma once

#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "freecoder/agent/transport.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::mcp {

/// A JSON-RPC transport to an MCP server.
class McpTransport {
 public:
  McpTransport() = default;
  virtual ~McpTransport() = default;

  McpTransport(const McpTransport&) = delete;
  McpTransport& operator=(const McpTransport&) = delete;

  /// Send a JSON-RPC request and return the matching response's full message
  /// (including `id`, `result` or `error`).
  [[nodiscard]] virtual core::Result<nlohmann::json> request(const nlohmann::json& message) = 0;

  /// Send a JSON-RPC notification (no response expected).
  [[nodiscard]] virtual core::Status notify(const nlohmann::json& message) = 0;

  /// Release resources / terminate a child process.
  virtual void close() = 0;
};

/// MCP `stdio` transport: spawns a server process and speaks newline-delimited
/// JSON over its stdin/stdout.
class StdioTransport final : public McpTransport {
 public:
  /// `command` is argv: executable first, then arguments.
  explicit StdioTransport(std::vector<std::string> command);
  ~StdioTransport() override;

  [[nodiscard]] core::Result<nlohmann::json> request(const nlohmann::json& message) override;
  [[nodiscard]] core::Status notify(const nlohmann::json& message) override;
  void close() override;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

/// MCP Streamable HTTP transport: one JSON-RPC message per HTTP POST.
class HttpTransport final : public McpTransport {
 public:
  HttpTransport(std::string endpoint, agent::HttpClient& http,
                std::string protocol_version = "2025-06-18");
  ~HttpTransport() override;

  [[nodiscard]] core::Result<nlohmann::json> request(const nlohmann::json& message) override;
  [[nodiscard]] core::Status notify(const nlohmann::json& message) override;
  void close() override;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace freecoder::mcp