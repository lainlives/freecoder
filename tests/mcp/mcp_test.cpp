#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "freecoder/mcp/bridge.hpp"
#include "freecoder/mcp/client.hpp"
#include "freecoder/mcp/transport.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::mcp {
namespace {

std::unique_ptr<McpClient> make_client() {
  const std::string path = std::string(FREECODER_TEST_BIN_DIR) + "/mcp_fake_server";
  auto transport = std::make_unique<StdioTransport>(std::vector<std::string>{path});
  return std::make_unique<McpClient>(std::move(transport));
}

TEST(Mcp, InitializesAndReportsServerInfo) {
  auto client = make_client();
  ASSERT_TRUE(client->initialize().has_value());
  EXPECT_TRUE(client->initialized());
  EXPECT_EQ(client->server_info().name, "fake");
  EXPECT_EQ(client->server_info().protocol_version, "2025-06-18");
}

TEST(Mcp, ListsTools) {
  auto client = make_client();
  ASSERT_TRUE(client->initialize().has_value());

  auto tools = client->list_tools();
  ASSERT_TRUE(tools.has_value()) << tools.error().message();
  ASSERT_EQ(tools->size(), 2U);
  EXPECT_EQ((*tools)[0].name, "echo");
  EXPECT_EQ((*tools)[1].name, "add");
  EXPECT_TRUE((*tools)[0].input_schema.is_object());
}

TEST(Mcp, CallsTool) {
  auto client = make_client();
  ASSERT_TRUE(client->initialize().has_value());

  auto result = client->call_tool("add", {{"a", 2}, {"b", 5}});
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result->at("content")[0].at("text"), "7");
  EXPECT_FALSE(result->at("isError").get<bool>());
}

TEST(Mcp, UnknownToolReportsError) {
  auto client = make_client();
  ASSERT_TRUE(client->initialize().has_value());
  auto result = client->call_tool("nope", nlohmann::json::object());
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::Internal);
}

TEST(Mcp, BridgeRegistersTools) {
  auto client = make_client();
  ASSERT_TRUE(client->initialize().has_value());

  plugin::ToolRegistry registry;
  auto count = register_tools(*client, registry, "mcp");
  ASSERT_TRUE(count.has_value()) << count.error().message();
  EXPECT_EQ(*count, 2U);
  EXPECT_TRUE(registry.contains("mcp.echo"));
  EXPECT_TRUE(registry.contains("mcp.add"));

  auto tool = registry.find("mcp.add");
  ASSERT_NE(tool, nullptr);
  plugin::ToolContext context;
  auto result = tool->invoke({{"a", 4}, {"b", 6}}, context);
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result->output.at("text"), "10");
}

}  // namespace
}  // namespace freecoder::mcp