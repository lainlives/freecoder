#include "freecoder/agent/openai_compat.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <vector>

#include "freecoder/agent/message.hpp"
#include "freecoder/agent/transport.hpp"
#include "freecoder/core/config.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::agent {
namespace {

using nlohmann::json;

/// A transport stub that replays a canned response, or feeds canned chunks to
/// the sink for streaming.
class MockHttpClient final : public HttpClient {
 public:
  HttpResponse response;
  std::vector<std::string> chunks;  ///< Fed to the sink when non-empty.
  HttpRequest last_request;
  int calls = 0;

  core::Result<HttpResponse> perform(const HttpRequest& request, const ChunkSink& sink,
                                     core::CancellationToken) override {
    last_request = request;
    ++calls;
    if (sink && !chunks.empty()) {
      for (const auto& chunk : chunks) {
        if (!sink(chunk)) {
          break;
        }
      }
      return response;
    }
    return response;
  }
};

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

// --- Pure encoding helpers ---------------------------------------------------

TEST(OpenAICompat, SanitizesToolNames) {
  EXPECT_EQ(sanitize_tool_name("core.echo"), "core_echo");
  EXPECT_EQ(sanitize_tool_name("github.create_issue"), "github_create_issue");
  EXPECT_EQ(sanitize_tool_name("a/b c"), "a_b_c");
  EXPECT_EQ(sanitize_tool_name(""), "tool");
  EXPECT_EQ(sanitize_tool_name(std::string(100, 'x')).size(), 64U);
}

TEST(OpenAICompat, CompletenessUrlDerivation) {
  OpenAICompatConfig config;
  config.base_url = "http://127.0.0.1:8080/v1";
  EXPECT_EQ(config.completions_url(), "http://127.0.0.1:8080/v1/chat/completions");

  config.base_url = "https://openrouter.ai/api/v1/";
  EXPECT_EQ(config.completions_url(), "https://openrouter.ai/api/v1/chat/completions");

  config.base_url = "http://localhost:9000/v1/chat/completions";
  EXPECT_EQ(config.completions_url(), "http://localhost:9000/v1/chat/completions");
}

TEST(OpenAICompat, EncodesAssistantToolCallsAndResults) {
  std::vector<Message> messages;
  messages.push_back(Message::text_message(Role::User, "reverse abc"));

  Message assistant =
      Message::assistant({Part::make_tool_call("call_1", "core.echo", {{"text", "abc"}})});
  messages.push_back(assistant);
  messages.push_back(Message::tool_result("call_1", "core.echo", {{"text", "cba"}}));

  const json encoded = to_openai_messages(messages);
  ASSERT_EQ(encoded.size(), 3U);
  EXPECT_EQ(encoded[0]["role"], "user");
  EXPECT_EQ(encoded[0]["content"], "reverse abc");

  ASSERT_TRUE(encoded[1].contains("tool_calls"));
  EXPECT_EQ(encoded[1]["tool_calls"][0]["function"]["name"], "core_echo");
  EXPECT_EQ(encoded[1]["tool_calls"][0]["id"], "call_1");

  EXPECT_EQ(encoded[2]["role"], "tool");
  EXPECT_EQ(encoded[2]["tool_call_id"], "call_1");
  EXPECT_EQ(json::parse(encoded[2]["content"].get<std::string>())["text"], "cba");
}

TEST(OpenAICompat, EncodeToolsMapsNames) {
  const ToolEncoding encoding = encode_tools({reverse_tool()});
  ASSERT_EQ(encoding.tools.size(), 1U);
  EXPECT_EQ(encoding.tools[0]["function"]["name"], "test_reverse");
  EXPECT_EQ(encoding.wire_to_original.at("test_reverse"), "test.reverse");
}

TEST(OpenAICompat, ParsesNonStreamingCompletion) {
  const json body = json::parse(R"({
    "model": "test-model",
    "choices": [{
      "message": {
        "role": "assistant",
        "content": "hi",
        "tool_calls": [{
          "id": "call_1",
          "type": "function",
          "function": {"name": "test_reverse", "arguments": "{\"text\":\"abc\"}"}
        }]
      },
      "finish_reason": "tool_calls"
    }],
    "usage": {"prompt_tokens": 10, "completion_tokens": 5}
  })");

  std::unordered_map<std::string, std::string> mapping{{"test_reverse", "test.reverse"}};
  auto response = OpenAICompatibleProvider::parse_completion(body, mapping);
  ASSERT_TRUE(response.has_value());
  EXPECT_EQ(response->finish_reason, FinishReason::ToolCalls);
  EXPECT_EQ(response->prompt_tokens, 10);
  EXPECT_EQ(response->completion_tokens, 5);
  EXPECT_EQ(response->message.text(), "hi");
  const auto calls = response->message.tool_calls();
  ASSERT_EQ(calls.size(), 1U);
  EXPECT_EQ(calls[0].name, "test.reverse");
  EXPECT_EQ(calls[0].arguments.at("text"), "abc");
}

// --- Provider over a mock transport ------------------------------------------

TEST(OpenAICompat, ProviderNonStreaming) {
  MockHttpClient http;
  http.response.status = 200;
  http.response.body = R"({
    "model": "test-model",
    "choices": [{"message": {"role": "assistant", "content": "hello"}, "finish_reason": "stop"}],
    "usage": {"prompt_tokens": 3, "completion_tokens": 2}
  })";

  OpenAICompatConfig config;
  config.base_url = "http://127.0.0.1:8080/v1";
  config.model = "test-model";
  OpenAICompatibleProvider provider(config, http);

  GenerateRequest request;
  request.messages = {Message::text_message(Role::User, "hi")};
  request.tools = {reverse_tool()};

  auto response = provider.generate(request, {});
  ASSERT_TRUE(response.has_value());
  EXPECT_EQ(response->message.text(), "hello");
  EXPECT_EQ(http.calls, 1);

  const json sent = json::parse(http.last_request.body);
  EXPECT_EQ(sent["model"], "test-model");
  ASSERT_TRUE(sent.contains("tools"));
  EXPECT_EQ(sent["tools"][0]["function"]["name"], "test_reverse");
  EXPECT_EQ(sent["tool_choice"], "auto");
  EXPECT_FALSE(sent.contains("stream"));
  EXPECT_EQ(http.last_request.url, "http://127.0.0.1:8080/v1/chat/completions");
}

TEST(OpenAICompat, ProviderStreamingAssemblesMessage) {
  auto sse = [](const json& chunk) { return "data: " + chunk.dump() + "\n\n"; };
  auto content_delta = [](const std::string& text) {
    return json{{"choices", json::array({json{{"delta", {{"content", text}}}}})}};
  };

  MockHttpClient http;
  http.response.status = 200;

  json tool_start = json::object();
  tool_start["index"] = 0;
  tool_start["id"] = "call_1";
  tool_start["type"] = "function";
  tool_start["function"] = {{"name", "test_reverse"}, {"arguments", "{\"text\":"}};

  json tool_cont = json::object();
  tool_cont["index"] = 0;
  tool_cont["function"] = {{"arguments", "\"abc\"}"}};

  auto tool_delta = [](const json& tc) {
    return json{{"choices", json::array({json{{"delta", {{"tool_calls", json::array({tc})}}}}})}};
  };
  json finish_chunk = json::object();
  finish_chunk["choices"] = json::array({json{{"delta", {{"tool_calls", json::array({tool_cont})}}},
                                              {"finish_reason", "tool_calls"}}});

  http.chunks = {
      sse(content_delta("Hel")),
      ": OPENROUTER PROCESSING\n\n",
      sse(content_delta("lo")),
      sse(tool_delta(tool_start)),
      sse(finish_chunk),
      sse(json{{"usage", {{"prompt_tokens", 7}, {"completion_tokens", 4}}}}),
      "data: [DONE]\n\n",
  };

  auto bus = core::EventBus::create();
  int delta_events = 0;
  auto sub = bus->subscribe("model.delta", [&](const core::Event&) { ++delta_events; });

  OpenAICompatConfig config;
  config.base_url = "http://127.0.0.1:8080/v1";
  config.model = "test-model";
  config.stream = true;
  OpenAICompatibleProvider provider(config, http, bus);

  GenerateRequest request;
  request.messages = {Message::text_message(Role::User, "reverse abc")};
  request.tools = {reverse_tool()};

  auto response = provider.generate(request, {});
  ASSERT_TRUE(response.has_value()) << response.error().message();
  EXPECT_EQ(response->message.text(), "Hello");
  EXPECT_EQ(response->finish_reason, FinishReason::ToolCalls);
  EXPECT_EQ(response->prompt_tokens, 7);
  EXPECT_EQ(response->completion_tokens, 4);

  const auto calls = response->message.tool_calls();
  ASSERT_EQ(calls.size(), 1U);
  EXPECT_EQ(calls[0].name, "test.reverse");
  EXPECT_EQ(calls[0].id, "call_1");
  EXPECT_EQ(calls[0].arguments.at("text"), "abc");
  EXPECT_EQ(delta_events, 2);
}

TEST(OpenAICompat, ProviderSurfacesHttpError) {
  MockHttpClient http;
  http.response.status = 401;
  http.response.body = R"({"error": {"message": "invalid api key", "code": 401}})";

  OpenAICompatConfig config;
  config.model = "test-model";
  OpenAICompatibleProvider provider(config, http);

  GenerateRequest request;
  request.messages = {Message::text_message(Role::User, "hi")};

  auto response = provider.generate(request, {});
  ASSERT_FALSE(response.has_value());
  EXPECT_EQ(response.error().code(), core::ErrorCode::Unauthenticated);
  EXPECT_NE(response.error().message().find("invalid api key"), std::string::npos);
}

// --- Factories ---------------------------------------------------------------

TEST(OpenAICompat, OpenRouterFactorySetsUrlAuthAndHeaders) {
  MockHttpClient http;
  http.response.status = 200;
  http.response.body =
      R"({"choices":[{"message":{"role":"assistant","content":"ok"},"finish_reason":"stop"}]})";

  auto config = openrouter_config("sk-test", "openai/gpt-4o-mini");
  OpenAICompatibleProvider provider(config, http);

  GenerateRequest request;
  request.messages = {Message::text_message(Role::User, "hi")};
  ASSERT_TRUE(provider.generate(request, {}).has_value());

  EXPECT_EQ(http.last_request.url, "https://openrouter.ai/api/v1/chat/completions");
  bool has_auth = false;
  bool has_referer = false;
  for (const auto& header : http.last_request.headers) {
    if (header.name == "Authorization") {
      has_auth = header.value == "Bearer sk-test";
    }
    if (header.name == "HTTP-Referer") {
      has_referer = true;
    }
  }
  EXPECT_TRUE(has_auth);
  EXPECT_TRUE(has_referer);

  const json sent = json::parse(http.last_request.body);
  EXPECT_TRUE(sent["stream"].get<bool>());
}

TEST(OpenAICompat, LlamaFactoryHasNoKeyAndLocalUrl) {
  auto config = llama_server_config();
  EXPECT_EQ(config.id, "llama-server");
  EXPECT_TRUE(config.api_key.empty());
  EXPECT_EQ(config.completions_url(), "http://127.0.0.1:8080/v1/chat/completions");
}

TEST(OpenAICompat, ConfigFromLayeredConfig) {
  auto config = core::Config::parse(R"({
    "model": {
      "provider": "openrouter",
      "name": "anthropic/claude-3.5-sonnet",
      "api_key": "sk-abc",
      "temperature": 0.2,
      "max_tokens": 512,
      "stream": false
    }
  })");
  ASSERT_TRUE(config.has_value());

  auto provider_config = openai_config_from(*config);
  ASSERT_TRUE(provider_config.has_value()) << provider_config.error().message();
  EXPECT_EQ(provider_config->id, "openrouter");
  EXPECT_EQ(provider_config->model, "anthropic/claude-3.5-sonnet");
  EXPECT_EQ(provider_config->api_key, "sk-abc");
  EXPECT_DOUBLE_EQ(provider_config->temperature, 0.2);
  EXPECT_EQ(provider_config->max_tokens, 512);
  EXPECT_FALSE(provider_config->stream);
}

TEST(OpenAICompat, ConfigRequiresModelName) {
  auto config = core::Config::parse(R"({"model": {"provider": "llama"}})");
  ASSERT_TRUE(config.has_value());
  auto provider_config = openai_config_from(*config);
  ASSERT_FALSE(provider_config.has_value());
  EXPECT_EQ(provider_config.error().code(), core::ErrorCode::FailedPrecondition);
}

}  // namespace
}  // namespace freecoder::agent