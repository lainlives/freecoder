#include "freecoder/mcp/bridge.hpp"

#include <string>
#include <utility>

#include "freecoder/plugin/tool.hpp"

namespace freecoder::mcp {
namespace {

using nlohmann::json;

/// Concatenate the text parts of an MCP tool result.
[[nodiscard]] std::string text_content(const json& result) {
  std::string out;
  for (const auto& part : result.value("content", json::array())) {
    if (part.value("type", std::string{}) == "text") {
      if (!out.empty()) {
        out += "\n";
      }
      out += part.value("text", std::string{});
    }
  }
  return out;
}

}  // namespace

core::Result<std::size_t> register_tools(McpClient& client, plugin::ToolRegistry& registry,
                                         std::string prefix) {
  auto tools = client.list_tools();
  if (!tools) {
    return std::unexpected(tools.error());
  }

  std::size_t count = 0;
  for (const auto& tool : *tools) {
    plugin::ToolDescriptor descriptor;
    descriptor.id = prefix.empty() ? tool.name : prefix + "." + tool.name;
    descriptor.name = tool.name;
    descriptor.description = tool.description;
    descriptor.input_schema =
        tool.input_schema.is_object() ? tool.input_schema : json{{"type", "object"}};
    descriptor.capabilities = {"mcp"};

    const std::string remote_name = tool.name;
    auto status = registry.add(plugin::make_tool(
        std::move(descriptor),
        [&client, remote_name](const json& input,
                               plugin::ToolContext&) -> core::Result<plugin::ToolResult> {
          auto result = client.call_tool(remote_name, input);
          if (!result) {
            return std::unexpected(result.error());
          }
          const bool is_error = result->value("isError", false);
          if (is_error) {
            return core::fail(core::ErrorCode::Internal,
                              "MCP tool '" + remote_name + "' failed: " + text_content(*result));
          }
          plugin::ToolResult tool_result;
          tool_result.output = {{"content", result->value("content", json::array())},
                                {"text", text_content(*result)}};
          return tool_result;
        }));
    if (status) {
      ++count;
    }
  }
  return count;
}

}  // namespace freecoder::mcp