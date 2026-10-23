#include "freecoder/agent/agent.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "freecoder/agent/model.hpp"
#include "freecoder/agent/session.hpp"
#include "freecoder/core/scheduler.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"
#include "freecoder/sdk/client.hpp"

namespace freecoder::agent {
namespace {

using namespace std::chrono_literals;

plugin::ToolDescriptor make_descriptor(std::string id) {
  plugin::ToolDescriptor descriptor;
  descriptor.id = std::move(id);
  descriptor.name = "test tool";
  descriptor.description = "a test tool";
  descriptor.input_schema = nlohmann::json::object();
  return descriptor;
}

void register_reverse_tool(plugin::ToolRegistry& registry) {
  (void)registry.add(plugin::make_tool(
      make_descriptor("test.reverse"),
      [](const nlohmann::json& input, plugin::ToolContext&) -> core::Result<plugin::ToolResult> {
        std::string text = input.value("text", std::string{});
        std::reverse(text.begin(), text.end());
        return plugin::ToolResult{.output = {{"text", text}}};
      }));
}

/// A model that always blocks past any reasonable step timeout.
class SlowModel final : public ModelProvider {
 public:
  [[nodiscard]] std::string_view id() const noexcept override { return "slow"; }

  [[nodiscard]] core::Result<GenerateResponse> generate(const GenerateRequest&,
                                                        core::CancellationToken) override {
    std::this_thread::sleep_for(60ms);
    GenerateResponse response;
    response.message = Message::assistant({Part::make_text("late")}, "slow");
    return response;
  }
};

TEST(Agent, CompletesTextOnlyRun) {
  ScriptedModel model;
  model.push_text("hello there");
  plugin::ToolRegistry tools;

  Agent agent(AgentDependencies{.model = &model, .tools = &tools});
  AgentConfig config;
  config.model = "scripted";

  auto run = agent.run({Message::text_message(Role::User, "hi")}, config);
  ASSERT_TRUE(run.has_value());
  EXPECT_EQ(run->state, AgentState::Done);
  ASSERT_EQ(run->transcript.size(), 2U);
  EXPECT_EQ(run->transcript.back().role, Role::Assistant);
  EXPECT_EQ(run->transcript.back().text(), "hello there");
}

TEST(Agent, ExecutesToolCallThenFinishes) {
  ScriptedModel model;
  model.push_tool_call("call_1", "test.reverse", {{"text", "abc"}});
  model.push_text("done");

  plugin::ToolRegistry tools;
  register_reverse_tool(tools);

  Agent agent(AgentDependencies{.model = &model, .tools = &tools});
  AgentConfig config;
  config.model = "scripted";

  auto run = agent.run({Message::text_message(Role::User, "reverse abc")}, config);
  ASSERT_TRUE(run.has_value());
  EXPECT_EQ(run->state, AgentState::Done);

  // user, assistant(tool_call), tool(result), assistant(text)
  ASSERT_EQ(run->transcript.size(), 4U);
  EXPECT_EQ(run->transcript[1].role, Role::Assistant);
  EXPECT_TRUE(run->transcript[1].has_tool_calls());
  EXPECT_EQ(run->transcript[2].role, Role::Tool);
  ASSERT_FALSE(run->transcript[2].parts.empty());
  EXPECT_EQ(run->transcript[2].parts[0].result.at("text"), "cba");
  EXPECT_EQ(run->transcript[3].text(), "done");
}

TEST(Agent, UnknownToolProducesErrorResult) {
  ScriptedModel model;
  model.push_tool_call("call_1", "does.not.exist", nlohmann::json::object());
  model.push_text("recovered");

  plugin::ToolRegistry tools;
  Agent agent(AgentDependencies{.model = &model, .tools = &tools});
  AgentConfig config;
  config.model = "scripted";

  auto run = agent.run({Message::text_message(Role::User, "go")}, config);
  ASSERT_TRUE(run.has_value());
  EXPECT_EQ(run->state, AgentState::Done);
  ASSERT_EQ(run->transcript.size(), 4U);
  EXPECT_TRUE(run->transcript[2].parts[0].is_error);
  EXPECT_EQ(run->transcript[2].parts[0].result.at("code"), "not_found");
}

TEST(Agent, StopsOnToolErrorWhenConfigured) {
  ScriptedModel model;
  model.push_tool_call("call_1", "does.not.exist", nlohmann::json::object());

  plugin::ToolRegistry tools;
  Agent agent(AgentDependencies{.model = &model, .tools = &tools});
  AgentConfig config;
  config.model = "scripted";
  config.stop_on_tool_error = true;

  auto run = agent.run({Message::text_message(Role::User, "go")}, config);
  ASSERT_TRUE(run.has_value());
  EXPECT_EQ(run->state, AgentState::Failed);
}

TEST(Agent, FailsWhenStepBudgetExhausted) {
  ScriptedModel model;
  // Every response requests a tool call, so the loop never stops on its own.
  for (int i = 0; i < 5; ++i) {
    model.push_tool_call("call_" + std::to_string(i), "test.reverse", {{"text", "x"}});
  }
  plugin::ToolRegistry tools;
  register_reverse_tool(tools);

  Agent agent(AgentDependencies{.model = &model, .tools = &tools});
  AgentConfig config;
  config.model = "scripted";
  config.max_steps = 3;

  auto run = agent.run({Message::text_message(Role::User, "go")}, config);
  ASSERT_TRUE(run.has_value());
  EXPECT_EQ(run->state, AgentState::Failed);
  EXPECT_EQ(run->error, "step budget exhausted");
}

TEST(Agent, CancellationBeforeRun) {
  ScriptedModel model;
  model.push_text("never");
  plugin::ToolRegistry tools;

  Agent agent(AgentDependencies{.model = &model, .tools = &tools});
  AgentConfig config;
  config.model = "scripted";

  auto token = core::CancellationToken::cancelled();
  auto run = agent.run({Message::text_message(Role::User, "go")}, config, token);
  ASSERT_TRUE(run.has_value());
  EXPECT_EQ(run->state, AgentState::Cancelled);
}

TEST(Agent, StepTimeoutFails) {
  SlowModel model;
  plugin::ToolRegistry tools;
  core::Scheduler scheduler(1);

  Agent agent(AgentDependencies{.model = &model, .tools = &tools, .scheduler = &scheduler});
  AgentConfig config;
  config.model = "slow";
  config.step_timeout = 5ms;

  auto run = agent.run({Message::text_message(Role::User, "go")}, config);
  ASSERT_TRUE(run.has_value());
  EXPECT_EQ(run->state, AgentState::Failed);
}

TEST(Agent, RequiresModelProvider) {
  plugin::ToolRegistry tools;
  Agent agent(AgentDependencies{.tools = &tools});
  AgentConfig config;
  auto run = agent.run({}, config);
  ASSERT_FALSE(run.has_value());
  EXPECT_EQ(run.error().code(), core::ErrorCode::FailedPrecondition);
}

TEST(Agent, PersistsTranscriptToSession) {
  auto session = SessionStore::in_memory();
  auto session_id = session->create_session();
  ASSERT_TRUE(session_id.has_value());

  ScriptedModel model;
  model.push_tool_call("call_1", "test.reverse", {{"text", "hi"}});
  model.push_text("bye");
  plugin::ToolRegistry tools;
  register_reverse_tool(tools);

  Agent agent(AgentDependencies{.model = &model, .tools = &tools, .session = session.get()});
  AgentConfig config;
  config.model = "scripted";
  config.session_id = *session_id;

  auto run = agent.run({Message::text_message(Role::User, "reverse hi")}, config);
  ASSERT_TRUE(run.has_value());
  EXPECT_EQ(run->state, AgentState::Done);

  EXPECT_EQ(session->message_count(*session_id), 4U);
  auto stored = session->messages(*session_id);
  ASSERT_TRUE(stored.has_value());
  ASSERT_EQ(stored->size(), 4U);
  EXPECT_EQ((*stored)[2].parts[0].result.at("text"), "ih");
}

// --- Context window ----------------------------------------------------------

TEST(Context, EstimatesTokens) {
  std::vector<Message> messages;
  messages.push_back(Message::text_message(Role::User, std::string(400, 'a')));
  EXPECT_GT(estimate_tokens(messages), 90U);
}

TEST(Context, TruncatesOldestKeepingSystem) {
  std::vector<Message> messages;
  messages.push_back(Message::text_message(Role::System, "system prompt"));
  for (int i = 0; i < 20; ++i) {
    messages.push_back(Message::text_message(Role::User, std::string(400, 'x')));
  }
  const std::size_t budget = 300;
  auto trimmed = truncate_messages(messages, budget);

  ASSERT_FALSE(trimmed.empty());
  EXPECT_EQ(trimmed.front().role, Role::System);
  EXPECT_LT(trimmed.size(), messages.size());
  EXPECT_LE(estimate_tokens(trimmed), budget);
}

TEST(Context, NoTruncationWhenWithinBudget) {
  std::vector<Message> messages{Message::text_message(Role::User, "short")};
  auto trimmed = truncate_messages(messages, 1000);
  EXPECT_EQ(trimmed.size(), messages.size());
}

// --- Multi-turn sessions -----------------------------------------------------

/// Records the message list of every request so continuity can be asserted.
class CapturingModel final : public ModelProvider {
 public:
  [[nodiscard]] std::string_view id() const noexcept override { return "capture"; }

  [[nodiscard]] core::Result<GenerateResponse> generate(const GenerateRequest& request,
                                                        core::CancellationToken) override {
    std::lock_guard lock(mutex_);
    requests_.push_back(request.messages);
    GenerateResponse response;
    response.message = Message::assistant({Part::make_text("ok")}, "capture");
    return response;
  }

  [[nodiscard]] std::vector<std::vector<Message>> requests() const {
    std::lock_guard lock(mutex_);
    return requests_;
  }

 private:
  mutable std::mutex mutex_;
  std::vector<std::vector<Message>> requests_;
};

TEST(Session, ContinuesAcrossTurns) {
  auto created =
      sdk::Client::create(sdk::ClientOptions{.persist_sessions = false, .load_plugins = false});
  ASSERT_TRUE(created.has_value());
  auto client = std::move(*created);
  (void)client->start();

  auto session = client->session_store()->create_session();
  ASSERT_TRUE(session.has_value());

  CapturingModel model;
  AgentConfig config;
  config.model = "capture";

  auto first = client->continue_session(model, *session, "my name is Ada", config);
  ASSERT_TRUE(first.has_value()) << first.error().message();
  auto second = client->continue_session(model, *session, "what is my name?", config);
  ASSERT_TRUE(second.has_value()) << second.error().message();

  const auto requests = model.requests();
  ASSERT_EQ(requests.size(), 2U);
  ASSERT_EQ(requests[0].size(), 1U);
  // The second request must carry the first exchange as context.
  EXPECT_GT(requests[1].size(), requests[0].size());
  bool saw_user = false;
  bool saw_assistant = false;
  for (const auto& message : requests[1]) {
    if (message.role == Role::User && message.text() == "my name is Ada") {
      saw_user = true;
    }
    if (message.role == Role::Assistant && message.text() == "ok") {
      saw_assistant = true;
    }
  }
  EXPECT_TRUE(saw_user);
  EXPECT_TRUE(saw_assistant);

  // The store holds exactly the two exchanges (no duplicated prior turns).
  auto stored = client->session_store()->messages(*session);
  ASSERT_TRUE(stored.has_value());
  EXPECT_EQ(stored->size(), 4U);
}

TEST(Session, PinnedMessagesEnterRequestBeforeLatestUserTurn) {
  auto session = SessionStore::in_memory();
  auto session_id = session->create_session();
  ASSERT_TRUE(session_id.has_value());

  Message prior_question = Message::text_message(Role::User, "old question");
  prior_question.id = "m_old_q";
  Message prior_answer = Message::text_message(Role::Assistant, "old answer");
  prior_answer.id = "m_old_a";
  ASSERT_TRUE(session->append(*session_id, prior_question));
  ASSERT_TRUE(session->append(*session_id, prior_answer));

  Message pinned = Message::text_message(Role::User, "PINNED NOTE");
  pinned.id = "m_pinned";
  nlohmann::json metadata = {{"pinned_messages", nlohmann::json::array({pinned})}};
  ASSERT_TRUE(session->update_metadata(*session_id, std::move(metadata)));

  CapturingModel model;
  Agent agent(AgentDependencies{.model = &model, .session = session.get()});
  AgentConfig config;
  config.model = "capture";
  config.session_id = *session_id;

  std::vector<Message> initial{prior_question, prior_answer};
  initial.push_back(Message::text_message(Role::User, "new question"));

  auto run = agent.run(std::move(initial), config);
  ASSERT_TRUE(run.has_value());
  ASSERT_EQ(run->state, AgentState::Done);

  const auto requests = model.requests();
  ASSERT_EQ(requests.size(), 1U);
  const auto& messages = requests.front();
  ASSERT_EQ(messages.size(), 4U);
  EXPECT_EQ(messages[0].text(), "old question");
  EXPECT_EQ(messages[1].text(), "old answer");
  EXPECT_EQ(messages[2].text(), "PINNED NOTE");
  EXPECT_EQ(messages[3].text(), "new question");

  // Pins are request-only: they must not leak into the transcript or store.
  for (const auto& message : run->transcript) {
    EXPECT_NE(message.text(), "PINNED NOTE");
  }
  auto stored = session->messages(*session_id);
  ASSERT_TRUE(stored.has_value());
  // Old question, old answer, new question, and the assistant reply.
  EXPECT_EQ(stored->size(), 4U);
  for (const auto& message : *stored) {
    EXPECT_NE(message.text(), "PINNED NOTE");
  }
}

}  // namespace
}  // namespace freecoder::agent