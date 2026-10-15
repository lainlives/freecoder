#pragma once

#include <chrono>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "freecoder/agent/model.hpp"
#include "freecoder/agent/transport.hpp"
#include "freecoder/core/config.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::agent {

/// Configuration for an OpenAI-compatible chat-completions endpoint.
///
/// This single provider serves llama-server (llama.cpp), OpenRouter, OpenAI,
/// and any other server implementing the OpenAI chat-completions schema.
struct OpenAICompatConfig {
  std::string id = "openai";  ///< Reported provider id.
  std::string base_url = "http://127.0.0.1:8080/v1";
  std::string api_key;  ///< Sent as `Authorization: Bearer`.
  std::string model;
  std::string organization;  ///< Optional `OpenAI-Organization`.
  std::map<std::string, std::string> extra_headers;
  bool stream = false;         ///< Use SSE streaming.
  bool include_usage = false;  ///< Request usage in stream.
  double temperature = -1.0;   ///< `< 0` leaves it unset.
  double top_p = -1.0;
  int max_tokens = -1;  ///< `< 0` leaves it unset.
  std::chrono::milliseconds timeout{120000};

  /// Full chat-completions URL, derived from `base_url` (adds `/chat/completions`).
  [[nodiscard]] std::string completions_url() const;
};

/// Encodes a message list into the OpenAI wire format.
[[nodiscard]] nlohmann::json to_openai_messages(const std::vector<Message>& messages);

/// Sanitizes a tool id into a name acceptable to OpenAI tool schemas
/// (`[a-zA-Z0-9_-]`, max 64 chars). Dots and other characters become `_`.
[[nodiscard]] std::string sanitize_tool_name(std::string_view id);

/// The result of encoding tool descriptors: the `tools` array plus a mapping
/// from sanitized wire name back to the original tool id.
struct ToolEncoding {
  nlohmann::json tools = nlohmann::json::array();
  std::unordered_map<std::string, std::string> wire_to_original;
};

[[nodiscard]] ToolEncoding encode_tools(const std::vector<plugin::ToolDescriptor>& descriptors);

/// An OpenAI-compatible model provider.
class OpenAICompatibleProvider final : public ModelProvider {
 public:
  OpenAICompatibleProvider(OpenAICompatConfig config, HttpClient& http,
                           std::shared_ptr<core::EventBus> bus = nullptr);

  [[nodiscard]] std::string_view id() const noexcept override { return config_.id; }

  [[nodiscard]] core::Result<GenerateResponse> generate(
      const GenerateRequest& request, core::CancellationToken cancellation) override;

  [[nodiscard]] const OpenAICompatConfig& config() const noexcept { return config_; }

  /// Parse a non-streaming chat-completion JSON body. Exposed for testing.
  [[nodiscard]] static core::Result<GenerateResponse> parse_completion(
      const nlohmann::json& body,
      const std::unordered_map<std::string, std::string>& wire_to_original);

 private:
  [[nodiscard]] nlohmann::json build_request_body(const GenerateRequest& request,
                                                  const ToolEncoding& tools) const;

  OpenAICompatConfig config_;
  HttpClient& http_;
  std::shared_ptr<core::EventBus> bus_;
};

// --- Named factories ---------------------------------------------------------

/// OpenRouter: OpenAI-compatible at `https://openrouter.ai/api/v1`, with the
/// recommended attribution headers.
[[nodiscard]] OpenAICompatConfig openrouter_config(std::string api_key, std::string model = {});

/// A local llama.cpp server (`llama-server`), which speaks OpenAI-compatible
/// chat completions and needs no API key by default.
[[nodiscard]] OpenAICompatConfig llama_server_config(
    std::string base_url = "http://127.0.0.1:8080/v1", std::string model = {});

/// Build an OpenAI-compatible config from the layered application config.
///
/// Reads `model.provider` (when `provider` is empty), `model.base_url`,
/// `model.api_key`, `model.name`, `model.temperature`, `model.max_tokens`,
/// `model.stream`, and `model.headers` (an object).
[[nodiscard]] core::Result<OpenAICompatConfig> openai_config_from(const core::Config& config,
                                                                  std::string_view provider = {});

}  // namespace freecoder::agent