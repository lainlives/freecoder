// A tiny MCP stdio server used by the tests. It speaks newline-delimited
// JSON-RPC 2.0 over stdin/stdout and implements initialize, tools/list and
// tools/call for two trivial tools.

#include <iostream>
#include <nlohmann/json.hpp>
#include <string>

namespace {

using nlohmann::json;

void reply(const json& id, json result) {
  std::cout << json{{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}}.dump() << "\n"
            << std::flush;
}

void error(const json& id, int code, const std::string& message) {
  std::cout << json{{"jsonrpc", "2.0"},
                    {"id", id},
                    {"error", {{"code", code}, {"message", message}}}}
                   .dump()
            << "\n"
            << std::flush;
}

}  // namespace

int main() {
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.empty()) {
      continue;
    }
    json request;
    try {
      request = json::parse(line);
    } catch (const json::exception&) {
      continue;
    }
    if (!request.contains("id")) {
      continue;  // notification (e.g. notifications/initialized)
    }
    const json id = request.at("id");
    const std::string method = request.value("method", "");

    if (method == "initialize") {
      reply(id, {{"protocolVersion", "2025-06-18"},
                 {"capabilities", {{"tools", json::object()}}},
                 {"serverInfo", {{"name", "fake"}, {"version", "0.0.1"}}}});
    } else if (method == "tools/list") {
      reply(id, {{"tools",
                  json::array({
                      {{"name", "echo"},
                       {"description", "Echo the text field"},
                       {"inputSchema",
                        {{"type", "object"}, {"properties", {{"text", {{"type", "string"}}}}}}}},
                      {{"name", "add"},
                       {"description", "Add a and b"},
                       {"inputSchema", {{"type", "object"}}}},
                  })}});
    } else if (method == "tools/call") {
      const json params = request.value("params", json::object());
      const std::string name = params.value("name", "");
      const json arguments = params.value("arguments", json::object());
      if (name == "echo") {
        reply(id, {{"content",
                    json::array({{{"type", "text"}, {"text", arguments.value("text", "")}}})},
                   {"isError", false}});
      } else if (name == "add") {
        const int sum = arguments.value("a", 0) + arguments.value("b", 0);
        reply(id, {{"content", json::array({{{"type", "text"}, {"text", std::to_string(sum)}}})},
                   {"isError", false}});
      } else {
        error(id, -32602, "unknown tool: " + name);
      }
    } else {
      error(id, -32601, "method not found: " + method);
    }
  }
  return 0;
}