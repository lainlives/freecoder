#include "freecoder/mcp/client.hpp"

#include <string>
#include <utility>
#include <vector>

#include "freecoder/version.hpp"

namespace freecoder::mcp {
namespace {

using nlohmann::json;

constexpr const char* kProtocolVersion = "2025-06-18";

}  // namespace

McpClient::McpClient(std::unique_ptr<McpTransport> transport, std::string client_name)
    : transport_(std::move(transport)), client_name_(std::move(client_name)) {}

McpClient::~McpClient() {
  if (transport_) {
    transport_->close();
  }
}

core::Result<json> McpClient::rpc(std::string_view method, json params) {
  json request;
  request["jsonrpc"] = "2.0";
  request["id"] = next_id_.fetch_add(1);
  request["method"] = std::string(method);
  if (!params.is_null()) {
    request["params"] = std::move(params);
  }

  auto response = transport_->request(request);
  if (!response) {
    return std::unexpected(response.error());
  }
  if (response->contains("error")) {
    const auto& error = response->at("error");
    const std::string message =
        error.is_object() ? error.value("message", std::string("MCP error")) : error.dump();
    return core::fail(core::ErrorCode::Internal, "MCP error: " + message);
  }
  return response->value("result", json::object());
}

core::Status McpClient::initialize() {
  json params;
  params["protocolVersion"] = kProtocolVersion;
  params["capabilities"] = json::object();
  params["clientInfo"] = {{"name", client_name_}, {"version", freecoder::kVersion}};

  auto result = rpc("initialize", std::move(params));
  if (!result) {
    return std::unexpected(result.error());
  }
  server_info_.protocol_version = result->value("protocolVersion", std::string{});
  if (result->contains("serverInfo") && result->at("serverInfo").is_object()) {
    server_info_.name = result->at("serverInfo").value("name", std::string{});
    server_info_.version = result->at("serverInfo").value("version", std::string{});
  }
  server_info_.capabilities = result->value("capabilities", json::object());

  auto status = transport_->notify({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}});
  if (!status) {
    return status;
  }
  initialized_ = true;
  return {};
}

core::Result<std::vector<McpToolInfo>> McpClient::list_tools() {
  auto result = rpc("tools/list", json::object());
  if (!result) {
    return std::unexpected(result.error());
  }
  std::vector<McpToolInfo> tools;
  for (const auto& entry : result->value("tools", json::array())) {
    McpToolInfo info;
    info.name = entry.value("name", std::string{});
    info.description = entry.value("description", std::string{});
    info.input_schema = entry.value("inputSchema", json{{"type", "object"}});
    if (!info.name.empty()) {
      tools.push_back(std::move(info));
    }
  }
  return tools;
}

core::Result<json> McpClient::call_tool(std::string_view name, const json& arguments) {
  return rpc("tools/call", {{"name", std::string(name)}, {"arguments", arguments}});
}

}  // namespace freecoder::mcp