#include "freecoder/sdk/builtin_task.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <nlohmann/json.hpp>
#include <string>

#include "freecoder/agent/model.hpp"
#include "freecoder/core/config.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::sdk {
namespace {

TEST(BuiltinTask, RunsSubagentAndReturnsResult) {
  plugin::ToolRegistry registry;
  ASSERT_TRUE(register_task_tools(registry).has_value());

  agent::ScriptedModel model("scripted");
  model.push_text("subagent answer");

  core::Config config;
  auto bus = core::EventBus::create();
  plugin::ToolContext context{&config, bus, {}, &model, &registry};

  auto tool = registry.find("task");
  ASSERT_NE(tool, nullptr);
  auto result = tool->invoke({{"prompt", "do the thing"}}, context);
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result->output.at("result"), "subagent answer");
  EXPECT_EQ(result->output.at("state"), "done");
}

TEST(BuiltinTask, FailsWithoutModel) {
  plugin::ToolRegistry registry;
  ASSERT_TRUE(register_task_tools(registry).has_value());

  core::Config config;
  auto bus = core::EventBus::create();
  plugin::ToolContext context{&config, bus, {}, nullptr, &registry};

  auto tool = registry.find("task");
  ASSERT_NE(tool, nullptr);
  auto result = tool->invoke({{"prompt", "hi"}}, context);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::FailedPrecondition);
}

TEST(BuiltinTask, RejectsMissingPrompt) {
  plugin::ToolRegistry registry;
  ASSERT_TRUE(register_task_tools(registry).has_value());

  core::Config config;
  auto bus = core::EventBus::create();
  plugin::ToolContext context{&config, bus, {}, nullptr, nullptr};

  auto tool = registry.find("task");
  ASSERT_NE(tool, nullptr);
  auto result = tool->invoke(nlohmann::json::object(), context);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::InvalidArgument);
}

}  // namespace
}  // namespace freecoder::sdk
