#include "freecoder/agent/agent.hpp"

#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "freecoder/agent/session.hpp"
#include "freecoder/core/log.hpp"

namespace freecoder::agent {
namespace {

using json = nlohmann::json;

/// Approximate tokens for a single string (chars / 4, rounded up).
[[nodiscard]] std::size_t estimate_string_tokens(const std::string& text) {
  return (text.size() + 3) / 4;
}

[[nodiscard]] std::size_t estimate_message_tokens(const Message& message) {
  std::size_t tokens = 4;  // per-message overhead
  for (const auto& part : message.parts) {
    tokens += estimate_string_tokens(part.text);
    tokens += estimate_string_tokens(part.arguments.dump());
    tokens += estimate_string_tokens(part.result.dump());
    tokens += estimate_string_tokens(part.tool_name);
  }
  return tokens;
}

}  // namespace

std::string_view to_string(AgentState state) noexcept {
  switch (state) {
    case AgentState::Idle:
      return "idle";
    case AgentState::Planning:
      return "planning";
    case AgentState::Acting:
      return "acting";
    case AgentState::Observing:
      return "observing";
    case AgentState::Done:
      return "done";
    case AgentState::Cancelled:
      return "cancelled";
    case AgentState::Failed:
      return "failed";
  }
  return "idle";
}

Agent::Agent(AgentDependencies dependencies) : deps_(std::move(dependencies)) {}

core::Result<GenerateResponse> Agent::generate(const GenerateRequest& request,
                                               const AgentConfig& config,
                                               core::CancellationToken cancellation) {
  if (!deps_.model) {
    return core::fail(core::ErrorCode::FailedPrecondition, "no model provider configured");
  }
  if (cancellation.is_cancelled()) {
    return core::fail(core::ErrorCode::Cancelled, "agent run was cancelled");
  }

  if (deps_.scheduler != nullptr) {
    auto future = deps_.scheduler->submit(
        [this, request, cancellation] { return deps_.model->generate(request, cancellation); });
    auto result = future.get_for(config.step_timeout);
    if (!result) {
      return std::unexpected(result.error());  // Timeout or Cancelled
    }
    return std::move(*result);  // Result<GenerateResponse>
  }

  return deps_.model->generate(request, cancellation);
}

core::Result<plugin::ToolResult> Agent::invoke_tool(const ToolCall& call, const AgentConfig& config,
                                                    core::CancellationToken cancellation) {
  if (!deps_.tools) {
    return core::fail(core::ErrorCode::FailedPrecondition, "no tool registry configured");
  }
  auto tool = deps_.tools->find(call.name);
  if (!tool) {
    return core::fail(core::ErrorCode::NotFound, "unknown tool: " + call.name);
  }

  if (deps_.scheduler != nullptr) {
    auto future = deps_.scheduler->submit(
        [this, tool, call, cancellation]() -> core::Result<plugin::ToolResult> {
          plugin::ToolContext ctx{deps_.config, deps_.bus,     cancellation, deps_.model,
                                  deps_.tools,  deps_.session, &session_id_};
          return tool->invoke(call.arguments, ctx);
        });
    auto result = future.get_for(config.tool_timeout);
    if (!result) {
      return std::unexpected(result.error());
    }
    return std::move(*result);  // Result<ToolResult>
  }

  plugin::ToolContext ctx{deps_.config, deps_.bus,     cancellation, deps_.model,
                          deps_.tools,  deps_.session, &session_id_};
  return tool->invoke(call.arguments, ctx);
}

void Agent::persist(const Message& message) {
  if (deps_.session != nullptr) {
    const auto status = deps_.session->append(session_id_, message);
    if (!status) {
      core::Log::logger()->warn("failed to persist message: {}", status.error().message());
    }
  }
}

void Agent::emit(std::string topic, nlohmann::json payload) {
  if (deps_.bus) {
    deps_.bus->publish(core::Event{std::move(topic), std::move(payload)});
  }
}

core::Result<AgentRun> Agent::run(std::vector<Message> initial, const AgentConfig& config,
                                  core::CancellationToken cancellation) {
  if (!deps_.model) {
    return core::fail(core::ErrorCode::FailedPrecondition, "no model provider configured");
  }

  session_id_ = config.session_id;
  transcript_ = std::move(initial);

  // Persist newly-added starting turns. Messages loaded from a prior session
  // already carry ids and must not be written again.
  for (auto& message : transcript_) {
    if (message.id.empty()) {
      message.id = make_id("msg");
      persist(message);
    }
  }

  AgentRun run;
  run.state = AgentState::Planning;

  std::vector<plugin::ToolDescriptor> tools;
  if (deps_.tools) {
    tools = deps_.tools->list();
  }

  for (int step = 0; step < config.max_steps; ++step) {
    run.steps = step;
    if (cancellation.is_cancelled()) {
      run.state = AgentState::Cancelled;
      run.error = "cancelled";
      break;
    }

    run.state = AgentState::Planning;
    emit("agent.step", {{"step", step}, {"state", "planning"}});

    GenerateRequest request;
    // Build request messages with pinned messages inserted before most recent user prompt
    std::vector<Message> request_messages = transcript_;
    if (deps_.session != nullptr) {
      // Get pinned messages from session metadata
      auto metadata_result = deps_.session->metadata(session_id_);
      if (metadata_result && metadata_result->is_object()) {
        auto metadata = *metadata_result;
        json pinned_json = metadata.value("pinned_messages", json::array());
        if (pinned_json.is_array()) {
          // Convert JSON messages to Message objects
          std::vector<Message> pinned_messages;
          for (const auto& item : pinned_json) {
            if (item.is_object()) {
              try {
                Message msg;
                from_json(item, msg);
                pinned_messages.push_back(std::move(msg));
              } catch (const nlohmann::json::exception&) {
                continue;
              }
            }
          }

          // Insert pinned messages before the most recent user message
          if (!pinned_messages.empty() && !request_messages.empty()) {
            // Find the last user message in transcript
            auto last_user_it =
                std::find_if(request_messages.rbegin(), request_messages.rend(),
                             [](const Message& m) { return m.role == agent::Role::User; });
            if (last_user_it != request_messages.rend()) {
              // Insert pinned messages before the last user message
              // (`base()` points one past the found element).
              auto insert_pos = std::prev(last_user_it.base());
              request_messages.insert(insert_pos, pinned_messages.begin(), pinned_messages.end());
            } else {
              // No user message found, append at end
              request_messages.insert(request_messages.end(), pinned_messages.begin(),
                                      pinned_messages.end());
            }
          }
        }
      }
    }
    request.messages = request_messages;
    request.tools = tools;
    request.model = config.model;
    request.options = config.options;

    auto response = generate(request, config, cancellation);
    if (!response) {
      run.state = response.error().code() == core::ErrorCode::Cancelled ? AgentState::Cancelled
                                                                        : AgentState::Failed;
      run.error = response.error().message();
      break;
    }

    Message assistant = std::move(response->message);
    if (assistant.id.empty()) {
      assistant.id = make_id("msg");
    }
    if (assistant.model.empty()) {
      assistant.model = config.model;
    }
    transcript_.push_back(assistant);
    persist(assistant);

    const auto calls = assistant.tool_calls();
    if (calls.empty()) {
      run.state = AgentState::Done;
      emit("agent.step", {{"step", step}, {"state", "done"}});
      break;
    }

    run.state = AgentState::Acting;
    emit("agent.step", {{"step", step}, {"state", "acting"}, {"tool_calls", calls.size()}});

    bool tool_failed = false;
    for (const auto& call : calls) {
      if (cancellation.is_cancelled()) {
        run.state = AgentState::Cancelled;
        run.error = "cancelled";
        tool_failed = true;
        break;
      }

      bool is_error = false;
      nlohmann::json output;
      auto result = invoke_tool(call, config, cancellation);
      if (result) {
        output = std::move(result->output);
      } else if (result.error().code() == core::ErrorCode::Cancelled) {
        run.state = AgentState::Cancelled;
        run.error = result.error().message();
        tool_failed = true;
        break;
      } else {
        is_error = true;
        output = {{"error", result.error().message()},
                  {"code", std::string(core::to_string(result.error().code()))}};
        if (config.stop_on_tool_error) {
          tool_failed = true;
        }
      }

      Message tool_message = Message::tool_result(call.id, call.name, std::move(output), is_error);
      if (tool_message.id.empty()) {
        tool_message.id = make_id("msg");
      }
      transcript_.push_back(tool_message);
      persist(tool_message);
      emit("agent.tool_result", {{"tool", call.name}, {"error", is_error}, {"step", step}});

      if (tool_failed && config.stop_on_tool_error) {
        run.state = AgentState::Failed;
        run.error = "tool error: " + call.name;
        break;
      }
    }

    if (tool_failed) {
      break;
    }
    run.state = AgentState::Observing;
    emit("agent.step", {{"step", step}, {"state", "observing"}});
  }

  if (run.state == AgentState::Planning || run.state == AgentState::Observing ||
      run.state == AgentState::Acting) {
    // Ran out of steps without the model choosing to stop.
    run.state = AgentState::Failed;
    run.steps = config.max_steps;
    run.error = "step budget exhausted";
  }

  run.transcript = transcript_;
  run.session_id = session_id_;
  emit("agent.finished", {{"state", std::string(to_string(run.state))}, {"steps", run.steps}});
  return run;
}

// --- Context window accounting ----------------------------------------------

std::size_t estimate_tokens(const std::vector<Message>& messages) {
  std::size_t total = 0;
  for (const auto& message : messages) {
    total += estimate_message_tokens(message);
  }
  return total;
}

std::vector<Message> truncate_messages(std::vector<Message> messages, std::size_t budget) {
  if (estimate_tokens(messages) <= budget) {
    return messages;
  }

  // Partition into system (always kept) and the rest.
  std::vector<Message> system;
  std::vector<Message> rest;
  for (auto& message : messages) {
    if (message.role == Role::System) {
      system.push_back(std::move(message));
    } else {
      rest.push_back(std::move(message));
    }
  }

  const std::size_t system_tokens = estimate_tokens(system);
  auto tail_tokens = [&rest, system_tokens](std::size_t start) {
    std::size_t total = system_tokens;
    for (std::size_t i = start; i < rest.size(); ++i) {
      total += estimate_message_tokens(rest[i]);
    }
    return total;
  };

  // Drop oldest from `rest` until the combined estimate fits the budget.
  std::size_t index = 0;
  while (index < rest.size() && tail_tokens(index) > budget) {
    ++index;
  }

  std::vector<Message> result = std::move(system);
  for (std::size_t i = index; i < rest.size(); ++i) {
    result.push_back(std::move(rest[i]));
  }
  return result;
}

}  // namespace freecoder::agent