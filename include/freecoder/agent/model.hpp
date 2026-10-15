#pragma once

#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "freecoder/agent/message.hpp"
#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/result.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::agent {

/// A request to a model provider.
struct GenerateRequest {
  std::vector<Message> messages;
  std::vector<plugin::ToolDescriptor> tools;
  std::string model;
  nlohmann::json options = nlohmann::json::object();
};

/// Why the model stopped generating.
enum class FinishReason { Stop, ToolCalls, Length, Error };

[[nodiscard]] std::string_view to_string(FinishReason reason) noexcept;

/// A model provider response.
struct GenerateResponse {
  Message message;  ///< Assistant message (text and/or tool calls).
  FinishReason finish_reason = FinishReason::Stop;
  int prompt_tokens = 0;
  int completion_tokens = 0;
};

/// The interface every model backend implements.
///
/// Providers are synchronous: `generate` blocks until the response is ready and
/// should honour `cancellation` cooperatively.
class ModelProvider {
 public:
  ModelProvider() = default;
  virtual ~ModelProvider() = default;

  ModelProvider(const ModelProvider&) = delete;
  ModelProvider& operator=(const ModelProvider&) = delete;

  [[nodiscard]] virtual std::string_view id() const noexcept = 0;

  [[nodiscard]] virtual core::Result<GenerateResponse> generate(
      const GenerateRequest& request, core::CancellationToken cancellation) = 0;
};

/// A scripted model for tests and local development.
///
/// Each queued `GenerateResponse` is returned by successive `generate` calls.
/// When the script is exhausted a plain assistant text response is produced.
class ScriptedModel final : public ModelProvider {
 public:
  explicit ScriptedModel(std::string id = "scripted");

  /// Enqueue a fully-formed response.
  void push(GenerateResponse response);

  /// Enqueue a text-only assistant response.
  void push_text(std::string text);

  /// Enqueue an assistant response requesting a single tool call.
  void push_tool_call(std::string call_id, std::string tool_name, nlohmann::json arguments);

  /// Enqueue a response with text followed by a tool call.
  void push_text_and_tool_call(std::string text, std::string call_id, std::string tool_name,
                               nlohmann::json arguments);

  /// Enqueue an error to be returned by the next `generate` call.
  void push_error(core::Error error);

  [[nodiscard]] std::string_view id() const noexcept override { return id_; }

  [[nodiscard]] core::Result<GenerateResponse> generate(
      const GenerateRequest& request, core::CancellationToken cancellation) override;

  /// Number of scripted responses consumed so far.
  [[nodiscard]] std::size_t calls() const;

 private:
  std::string id_;
  mutable std::mutex mutex_;
  std::deque<core::Result<GenerateResponse>> script_;
  std::size_t calls_ = 0;
};

}  // namespace freecoder::agent