#include "freecoder/sdk/builtin_task.hpp"

#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

#include "freecoder/agent/agent.hpp"
#include "freecoder/agent/message.hpp"
#include "freecoder/core/log.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::sdk {
namespace {

using nlohmann::json;

/// The final assistant text in a transcript (empty if none).
[[nodiscard]] std::string final_text(const std::vector<agent::Message>& transcript) {
  for (auto it = transcript.rbegin(); it != transcript.rend(); ++it) {
    if (it->role == agent::Role::Assistant) {
      std::string text = it->text();
      if (!text.empty()) {
        return text;
      }
    }
  }
  return {};
}

core::Result<plugin::ToolResult> task_tool(const json& input, plugin::ToolContext& ctx) {
  if (!input.is_object() || !input.contains("prompt") || !input.at("prompt").is_string()) {
    return core::fail(core::ErrorCode::InvalidArgument, "expected a string field 'prompt'");
  }
  if (ctx.model == nullptr) {
    return core::fail(core::ErrorCode::FailedPrecondition,
                      "no model provider available for the subagent");
  }
  if (ctx.tools == nullptr) {
    return core::fail(core::ErrorCode::FailedPrecondition,
                      "no tool registry available for the subagent");
  }

  // The subagent sees every tool except `task` (no unbounded recursion).
  plugin::ToolRegistry subagent_tools;
  for (const auto& descriptor : ctx.tools->list()) {
    if (descriptor.id == "task") {
      continue;
    }
    if (auto tool = ctx.tools->find(descriptor.id)) {
      if (auto added = subagent_tools.add(tool); !added) {
        core::Log::logger()->warn("subagent: could not expose tool '{}': {}", descriptor.id,
                                  added.error().message());
      }
    }
  }

  agent::AgentDependencies dependencies;
  dependencies.model = ctx.model;
  dependencies.tools = &subagent_tools;
  dependencies.config = ctx.config;
  dependencies.bus = ctx.bus;

  agent::Agent subagent(dependencies);
  agent::AgentConfig config;
  config.max_steps = 12;

  std::vector<agent::Message> initial = {
      agent::Message::text_message(agent::Role::User, input.at("prompt").get<std::string>())};
  auto run = subagent.run(std::move(initial), config, ctx.cancellation);
  if (!run) {
    return std::unexpected(run.error());
  }

  json out = {{"result", final_text(run->transcript)},
              {"steps", run->steps},
              {"state", std::string(agent::to_string(run->state))}};
  return plugin::ToolResult{.output = std::move(out)};
}

}  // namespace

core::Status register_task_tools(plugin::ToolRegistry& registry) {
  plugin::ToolDescriptor descriptor;
  descriptor.id = "task";
  descriptor.name = "Run subagent";
  descriptor.description =
      "Run a nested agent loop for a self-contained subtask and return its result text.";
  descriptor.input_schema = {
      {"type", "object"},
      {"properties", {{"prompt", {{"type", "string"}}}, {"description", {{"type", "string"}}}}},
      {"required", json::array({"prompt"})},
  };
  descriptor.capabilities = {"agent"};
  return registry.add(plugin::make_tool(std::move(descriptor), task_tool));
}

}  // namespace freecoder::sdk
