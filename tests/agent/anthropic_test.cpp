#include "freecoder/agent/anthropic.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "freecoder/agent/message.hpp"
#include "freecoder/core/config.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/plugin/tool.hpp"
#include "mock_transport.hpp"

namespace freecoder::agent {
namespace {

using nlohmann::json;

plugin::ToolDescriptor reverse_tool() {
  plugin::ToolDescriptor descriptor;
  descriptor.id = "test.reverse";
  descriptor.name = "Reverse";
  descriptor.description = "Reverse text.";
  descriptor.input_schema = {
      {"type", "object"},
      {"properties", {{"text", {{"type", "string"}}}}},
  };
  return descriptor;
}

// --- Encoding ----------------------------------------------------------------

TEST(Anthropic, EncodesToolsWithSanitizedNames) {
  const AnthropicToolEncoding encoding = encode_anthropic_tools({reverse_tool()});
  ASSERT_EQ(encoding.tools.size(), 1U);
  EXPECT_EQ(encoding.tools[0]["name"], "test_reverse");
  EXPECT_TRUE(encoding.tools[0].contains("input_schema"));
  EXPECT_EQ(encoding.wire_to_original.at("test_reverse"), "test.reverse");
}

TEST(Anthropic, HoistsSystemAndMapsToolResults) {
  std::vector<Message> messages;
  messages.push_back(Message::text_message(Role::System, "be terse"));
  messages.push_back(Message::text_message(Role::User, "reverse abc"));
  messages.push_back(
      Message::assistant({Part::make_tool_call("toolu_1", "test.reverse", {{"text", "abc"}})}));
  messages.push_back(Message::tool_result("toolu_1", "test.reverse", {{"text", "cba"}}));

  std::string system;
  const json encoded = to_anthropic_messages(messages, system);
  EXPECT_EQ(system, "be terse");

  ASSERT_EQ(encoded.size(), 3U);  // user, assistant, tool-result-as-user
  EXPECT_EQ(encoded[0]["role"], "user");

  ASSERT_TRUE(encoded[1].contains("content"));
  const auto& assistant_blocks = encoded[1]["content"];
  ASSERT_EQ(assistant_blocks.size(), 1U);
  EXPECT_EQ(assistant_blocks[0]["type"], "tool_use");
  EXPECT_EQ(assistant_blocks[0]["name"], "test_reverse");
  EXPECT_EQ(assistant_blocks[0]["id"], "toolu_1");

  ASSERT_EQ(encoded[2]["role"], "user");
  EXPECT_EQ(encoded[2]["content"][0]["type"], "tool_result");
  EXPECT_EQ(encoded[2]["content"][0]["tool_use_id"], "toolu_1");
}

TEST(Anthropic, MergesConsecutiveToolResults) {
  std::vector<Message> messages;
  messages.push_back(Message::text_message(Role::User, "go"));
  messages.push_back(Message::assistant({Part::make_tool_call("a", "t", json::object()),
                                         Part::make_tool_call("b", "t", json::object())}));
  messages.push_back(Message::tool_result("a", "t", {{"n", 1}}));
  messages.push_back(Message::tool_result("b", "t", {{"n", 2}}));

  std::string system;
  const json encoded = to_anthropic_messages(messages, system);
  ASSERT_EQ(encoded.size(), 3U);
  EXPECT_EQ(encoded[2]["role"], "user");
  ASSERT_EQ(encoded[2]["content"].size(), 2U);
  EXPECT_EQ(encoded[2]["content"][0]["tool_use_id"], "a");
  EXPECT_EQ(encoded[2]["content"][1]["tool_use_id"], "b");
}

TEST(Anthropic, ParsesNonStreamingMessage) {
  const json body = json::parse(R"({
    "id": "msg_1",
    "model": "claude-x",
    "content": [
      {"type": "text", "text": "hi"},
      {"type": "tool_use", "id": "toolu_1", "name": "test_reverse", "input": {"text": "abc"}}
    ],
    "stop_reason": "tool_use",
    "usage": {"input_tokens": 12, "output_tokens": 6}
  })");
  std::unordered_map<std::string, std::string> mapping{{"test_reverse", "test.reverse"}};

  auto response = AnthropicProvider::parse_message(body, mapping);
  ASSERT_TRUE(response.has_value());
  EXPECT_EQ(response->finish_reason, FinishReason::ToolCalls);
  EXPECT_EQ(response->prompt_tokens, 12);
  EXPECT_EQ(response->completion_tokens, 6);
  EXPECT_EQ(response->message.text(), "hi");
  const auto calls = response->message.tool_calls();
  ASSERT_EQ(calls.size(), 1U);
  EXPECT_EQ(calls[0].name, "test.reverse");
  EXPECT_EQ(calls[0].arguments.at("text"), "abc");
}

// --- Provider ----------------------------------------------------------------

TEST(Anthropic, ProviderNonStreamingRequestShape) {
  test::MockHttpClient http;
  http.response.status = 200;
  http.response.body =
      R"({"content":[{"type":"text","text":"ok"}],"stop_reason":"end_turn","usage":{"input_tokens":1,"output_tokens":1}})";

  auto config = anthropic_config("ak-test", "claude-3-5-haiku-latest");
  config.stream = false;
  AnthropicProvider provider(config, http);

  GenerateRequest request;
  request.messages = {Message::text_message(Role::System, "sys"),
                      Message::text_message(Role::User, "hello")};
  request.tools = {reverse_tool()};

  auto response = provider.generate(request, {});
  ASSERT_TRUE(response.has_value()) << response.error().message();
  EXPECT_EQ(response->message.text(), "ok");

  EXPECT_EQ(http.last_request.url, "https://api.anthropic.com/v1/messages");
  bool has_key = false;
  bool has_version = false;
  for (const auto& header : http.last_request.headers) {
    if (header.name == "x-api-key") {
      has_key = header.value == "ak-test";
    }
    if (header.name == "anthropic-version") {
      has_version = true;
    }
  }
  EXPECT_TRUE(has_key);
  EXPECT_TRUE(has_version);

  const json sent = json::parse(http.last_request.body);
  EXPECT_EQ(sent["model"], "claude-3-5-haiku-latest");
  EXPECT_EQ(sent["system"], "sys");
  EXPECT_TRUE(sent["max_tokens"].is_number());
  EXPECT_EQ(sent["tools"][0]["name"], "test_reverse");
  EXPECT_FALSE(sent.contains("stream"));
}

TEST(Anthropic, ProviderStreamingAssemblesMessage) {
  auto sse = [](const json& event) { return "data: " + event.dump() + "\n\n"; };

  test::MockHttpClient http;
  http.response.status = 200;
  http.chunks = {
      sse(json{{"type", "message_start"},
               {"message",
                {{"id", "msg_1"},
                 {"model", "claude-x"},
                 {"usage", {{"input_tokens", 9}, {"output_tokens", 0}}}}}}),
      sse(json{{"type", "content_block_start"},
               {"index", 0},
               {"content_block", {{"type", "text"}, {"text", ""}}}}),
      sse(json{{"type", "content_block_delta"},
               {"index", 0},
               {"delta", {{"type", "text_delta"}, {"text", "Hel"}}}}),
      sse(json{{"type", "content_block_delta"},
               {"index", 0},
               {"delta", {{"type", "text_delta"}, {"text", "lo"}}}}),
      sse(json{{"type", "content_block_stop"}, {"index", 0}}),
      sse(json{{"type", "content_block_start"},
               {"index", 1},
               {"content_block",
                {{"type", "tool_use"},
                 {"id", "toolu_1"},
                 {"name", "test_reverse"},
                 {"input", json::object()}}}}),
      sse(json{{"type", "content_block_delta"},
               {"index", 1},
               {"delta", {{"type", "input_json_delta"}, {"partial_json", "{\"text\":"}}}}),
      sse(json{{"type", "content_block_delta"},
               {"index", 1},
               {"delta", {{"type", "input_json_delta"}, {"partial_json", "\"abc\"}"}}}}),
      sse(json{{"type", "content_block_stop"}, {"index", 1}}),
      sse(json{{"type", "message_delta"},
               {"delta", {{"stop_reason", "tool_use"}}},
               {"usage", {{"output_tokens", 6}}}}),
      sse(json{{"type", "message_stop"}}),
  };

  auto bus = core::EventBus::create();
  int deltas = 0;
  auto sub = bus->subscribe("model.delta", [&](const core::Event&) { ++deltas; });

  auto config = anthropic_config("ak", "claude-x");
  AnthropicProvider provider(config, http, bus);

  GenerateRequest request;
  request.messages = {Message::text_message(Role::User, "reverse abc")};
  request.tools = {reverse_tool()};

  auto response = provider.generate(request, {});
  ASSERT_TRUE(response.has_value()) << response.error().message();
  EXPECT_EQ(response->message.text(), "Hello");
  EXPECT_EQ(response->finish_reason, FinishReason::ToolCalls);
  EXPECT_EQ(response->prompt_tokens, 9);
  EXPECT_EQ(response->completion_tokens, 6);

  const auto calls = response->message.tool_calls();
  ASSERT_EQ(calls.size(), 1U);
  EXPECT_EQ(calls[0].name, "test.reverse");
  EXPECT_EQ(calls[0].id, "toolu_1");
  EXPECT_EQ(calls[0].arguments.at("text"), "abc");
  EXPECT_EQ(deltas, 2);
}

TEST(Anthropic, ProviderSurfacesAuthError) {
  test::MockHttpClient http;
  http.response.status = 401;
  http.response.body =
      R"({"type":"error","error":{"type":"authentication_error","message":"invalid x-api-key"}})";

  auto config = anthropic_config("bad", "claude-x");
  config.stream = false;
  AnthropicProvider provider(config, http);

  GenerateRequest request;
  request.messages = {Message::text_message(Role::User, "hi")};

  auto response = provider.generate(request, {});
  ASSERT_FALSE(response.has_value());
  EXPECT_EQ(response.error().code(), core::ErrorCode::Unauthenticated);
  EXPECT_NE(response.error().message().find("invalid x-api-key"), std::string::npos);
}

TEST(Anthropic, ConfigFromLayeredConfig) {
  auto config = core::Config::parse(R"({
    "model": {"provider": "anthropic", "name": "claude-3-5-sonnet-latest",
              "api_key": "ak-1", "max_tokens": 2048, "stream": false}
  })");
  ASSERT_TRUE(config.has_value());
  auto anthropic = anthropic_config_from(*config);
  ASSERT_TRUE(anthropic.has_value()) << anthropic.error().message();
  EXPECT_EQ(anthropic->model, "claude-3-5-sonnet-latest");
  EXPECT_EQ(anthropic->api_key, "ak-1");
  EXPECT_EQ(anthropic->max_tokens, 2048);
  EXPECT_FALSE(anthropic->stream);
  EXPECT_EQ(anthropic->messages_url(), "https://api.anthropic.com/v1/messages");
}

}  // namespace
}  // namespace freecoder::agent