#include "freecoder/plugin/registry.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace freecoder::plugin {
namespace {

ToolDescriptor make_descriptor(std::string id) {
  ToolDescriptor descriptor;
  descriptor.id = std::move(id);
  descriptor.name = "Test Tool";
  descriptor.description = "A tool used in tests.";
  descriptor.input_schema = nlohmann::json::object();
  return descriptor;
}

std::shared_ptr<ITool> make_echo_tool(std::string id) {
  return make_tool(make_descriptor(std::move(id)),
                   [](const nlohmann::json& input, ToolContext&) -> core::Result<ToolResult> {
                     return ToolResult{.output = input};
                   });
}

TEST(ToolRegistry, AddAndFind) {
  ToolRegistry registry;
  ASSERT_TRUE(registry.add(make_echo_tool("core.echo")).has_value());
  EXPECT_TRUE(registry.contains("core.echo"));
  EXPECT_EQ(registry.size(), 1U);
}

TEST(ToolRegistry, RejectsDuplicateId) {
  ToolRegistry registry;
  ASSERT_TRUE(registry.add(make_echo_tool("dup")).has_value());
  auto second = registry.add(make_echo_tool("dup"));
  ASSERT_FALSE(second.has_value());
  EXPECT_EQ(second.error().code(), core::ErrorCode::AlreadyExists);
}

TEST(ToolRegistry, RejectsEmptyId) {
  ToolRegistry registry;
  auto status = registry.add(make_echo_tool(""));
  ASSERT_FALSE(status.has_value());
  EXPECT_EQ(status.error().code(), core::ErrorCode::InvalidArgument);
}

TEST(ToolRegistry, RemoveMissingIsNotFound) {
  ToolRegistry registry;
  auto status = registry.remove("ghost");
  ASSERT_FALSE(status.has_value());
  EXPECT_EQ(status.error().code(), core::ErrorCode::NotFound);
}

TEST(ToolRegistry, InvokesTool) {
  ToolRegistry registry;
  ASSERT_TRUE(registry.add(make_echo_tool("core.echo")).has_value());
  auto tool = registry.find("core.echo");
  ASSERT_NE(tool, nullptr);

  ToolContext ctx;
  auto result = tool->invoke({{"hello", "world"}}, ctx);
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result->output.at("hello"), "world");
}

TEST(ToolRegistry, ListIsSortedById) {
  ToolRegistry registry;
  ASSERT_TRUE(registry.add(make_echo_tool("b")).has_value());
  ASSERT_TRUE(registry.add(make_echo_tool("a")).has_value());
  ASSERT_TRUE(registry.add(make_echo_tool("c")).has_value());

  const auto list = registry.list();
  ASSERT_EQ(list.size(), 3U);
  EXPECT_EQ(list[0].id, "a");
  EXPECT_EQ(list[1].id, "b");
  EXPECT_EQ(list[2].id, "c");
}

}  // namespace
}  // namespace freecoder::plugin
