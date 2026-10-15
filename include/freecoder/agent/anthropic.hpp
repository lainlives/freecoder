#pragma once

#include <chrono>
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

/// Configuration for the Anthropic Messages API.
struct AnthropicConfig {
  std::string id = "anthropic";
  std::string base_url = "https://api.anthropic.com/v1";
  std::string api_key;
  std::string model;
  std::string anthropic_version = "2023-06-01";
  bool stream = true;
  double temperature = -1.0;  ///< `< 0` leaves it unset.
  double top_p = -1.0;
  int max_tokens = 4096;  ///< Required by the API; a sane default.
  std::chrono::milliseconds timeout{120000};

  [[nodiscard]] std::string messages_url() const;
};

/// The result of encoding tool descriptors for the Messages API.
struct AnthropicToolEncoding {
  nlohmann::json tools = nlohmann::json::array();
  std::unordered_map<std::string, std::string> wire_to_original;
};

[[nodiscard]] AnthropicToolEncoding encode_anthropic_tools(
    const std::vector<plugin::ToolDescriptor>& descriptors);

/// Encode messages into the Anthropic wire format. System messages are hoisted
/// into `system_out`; consecutive tool results are merged into one user turn.
[[nodiscard]] nlohmann::json to_anthropic_messages(const std::vector<Message>& messages,
                                                   std::string& system_out);

/// The Anthropic Messages API model provider.
class AnthropicProvider final : public ModelProvider {
 public:
  AnthropicProvider(AnthropicConfig config, HttpClient& http,
                    std::shared_ptr<core::EventBus> bus = nullptr);

  [[nodiscard]] std::string_view id() const noexcept override { return config_.id; }

  [[nodiscard]] core::Result<GenerateResponse> generate(
      const GenerateRequest& request, core::CancellationToken cancellation) override;

  [[nodiscard]] const AnthropicConfig& config() const noexcept { return config_; }

  /// Parse a non-streaming Messages response. Exposed for testing.
  [[nodiscard]] static core::Result<GenerateResponse> parse_message(
      const nlohmann::json& body,
      const std::unordered_map<std::string, std::string>& wire_to_original);

 private:
  [[nodiscard]] nlohmann::json build_request_body(const GenerateRequest& request,
                                                  const AnthropicToolEncoding& tools) const;

  AnthropicConfig config_;
  HttpClient& http_;
  std::shared_ptr<core::EventBus> bus_;
};

/// `https://api.anthropic.com/v1`, requiring an API key.
[[nodiscard]] AnthropicConfig anthropic_config(std::string api_key, std::string model = {});

/// Build an Anthropic config from the layered application config.
[[nodiscard]] core::Result<AnthropicConfig> anthropic_config_from(const core::Config& config,
                                                                  std::string_view provider = {});

}  // namespace freecoder::agent