#pragma once

#include <chrono>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "freecoder/agent/message.hpp"
#include "freecoder/agent/model.hpp"
#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/config.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/core/result.hpp"
#include "freecoder/core/scheduler.hpp"
#include "freecoder/plugin/registry.hpp"

namespace freecoder::agent {

class SessionStore;  // forward declaration (optional dependency)

/// Discrete states of the agent loop.
enum class AgentState {
  Idle,
  Planning,
  Acting,
  Observing,
  Done,
  Cancelled,
  Failed,
};

[[nodiscard]] std::string_view to_string(AgentState state) noexcept;

/// Limits and parameters for a single agent run.
struct AgentConfig {
  std::string model;
  std::string session_id;  ///< Persistence target when a session store is set.
  int max_steps = 16;
  std::chrono::milliseconds step_timeout{30000};
  std::chrono::milliseconds tool_timeout{120000};
  bool stop_on_tool_error = false;
  nlohmann::json options = nlohmann::json::object();
};

/// The outcome of an agent run.
struct AgentRun {
  std::vector<Message> transcript;
  AgentState state = AgentState::Idle;
  int steps = 0;
  std::string error;
  std::string session_id;  ///< Session the transcript was persisted to, if any.

  [[nodiscard]] bool ok() const noexcept { return state == AgentState::Done; }
};

/// Non-owning dependencies of an `Agent`. The referenced objects must outlive
/// the agent.
struct AgentDependencies {
  ModelProvider* model = nullptr;
  plugin::ToolRegistry* tools = nullptr;
  const core::Config* config = nullptr;
  std::shared_ptr<core::EventBus> bus;
  core::Scheduler* scheduler = nullptr;  ///< Enables per-step/tool timeouts.
  SessionStore* session = nullptr;       ///< Persists messages when set.
};

/// Drives a model/tool conversation to completion.
///
/// Loop (per step): Planning -> model.generate -> (Acting -> tool results ->
/// Observing) -> repeat, until the model stops requesting tools or the step
/// budget is exhausted.
class Agent {
 public:
  explicit Agent(AgentDependencies dependencies);

  Agent(const Agent&) = delete;
  Agent& operator=(const Agent&) = delete;

  /// Run the loop starting from `initial` messages. Blocking; honours
  /// `cancellation` between steps and during model/tool calls.
  [[nodiscard]] core::Result<AgentRun> run(std::vector<Message> initial, const AgentConfig& config,
                                           core::CancellationToken cancellation = {});

  /// The transcript produced by the most recent run.
  [[nodiscard]] const std::vector<Message>& transcript() const noexcept { return transcript_; }

 private:
  [[nodiscard]] core::Result<GenerateResponse> generate(const GenerateRequest& request,
                                                        const AgentConfig& config,
                                                        core::CancellationToken cancellation);

  [[nodiscard]] core::Result<plugin::ToolResult> invoke_tool(const ToolCall& call,
                                                             const AgentConfig& config,
                                                             core::CancellationToken cancellation);

  void persist(const Message& message);
  void emit(std::string topic, nlohmann::json payload);

  AgentDependencies deps_;
  std::vector<Message> transcript_;
  std::string session_id_;
};

// --- Context window accounting ----------------------------------------------

/// Rough token count for a message list (character-based estimate).
[[nodiscard]] std::size_t estimate_tokens(const std::vector<Message>& messages);

/// Drop the oldest non-system messages until the estimate fits `budget`.
/// System messages are always retained. Returns the trimmed transcript.
[[nodiscard]] std::vector<Message> truncate_messages(std::vector<Message> messages,
                                                     std::size_t budget);

}  // namespace freecoder::agent