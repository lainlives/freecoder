#include "freecoder/agent/model.hpp"

#include <utility>

namespace freecoder::agent {

std::string_view to_string(FinishReason reason) noexcept {
  switch (reason) {
    case FinishReason::Stop:
      return "stop";
    case FinishReason::ToolCalls:
      return "tool_calls";
    case FinishReason::Length:
      return "length";
    case FinishReason::Error:
      return "error";
  }
  return "stop";
}

ScriptedModel::ScriptedModel(std::string id) : id_(std::move(id)) {}

void ScriptedModel::push(GenerateResponse response) {
  std::lock_guard lock(mutex_);
  script_.push_back(std::move(response));
}

void ScriptedModel::push_text(std::string text) {
  GenerateResponse response;
  response.message = Message::assistant({Part::make_text(std::move(text))}, id_);
  response.finish_reason = FinishReason::Stop;
  push(std::move(response));
}

void ScriptedModel::push_tool_call(std::string call_id, std::string tool_name,
                                   nlohmann::json arguments) {
  GenerateResponse response;
  response.message = Message::assistant(
      {Part::make_tool_call(std::move(call_id), std::move(tool_name), std::move(arguments))}, id_);
  response.finish_reason = FinishReason::ToolCalls;
  push(std::move(response));
}

void ScriptedModel::push_text_and_tool_call(std::string text, std::string call_id,
                                            std::string tool_name, nlohmann::json arguments) {
  GenerateResponse response;
  std::vector<Part> parts;
  parts.push_back(Part::make_text(std::move(text)));
  parts.push_back(
      Part::make_tool_call(std::move(call_id), std::move(tool_name), std::move(arguments)));
  response.message = Message::assistant(std::move(parts), id_);
  response.finish_reason = FinishReason::ToolCalls;
  push(std::move(response));
}

void ScriptedModel::push_error(core::Error error) {
  std::lock_guard lock(mutex_);
  script_.push_back(std::unexpected(std::move(error)));
}

core::Result<GenerateResponse> ScriptedModel::generate(const GenerateRequest& /*request*/,
                                                       core::CancellationToken cancellation) {
  if (cancellation.is_cancelled()) {
    return core::fail(core::ErrorCode::Cancelled, "model generation was cancelled");
  }

  std::lock_guard lock(mutex_);
  ++calls_;
  if (script_.empty()) {
    GenerateResponse response;
    response.message = Message::assistant({Part::make_text("(script exhausted)")}, id_);
    response.finish_reason = FinishReason::Stop;
    if (response.message.id.empty()) {
      response.message.id = make_id("msg");
    }
    return response;
  }
  core::Result<GenerateResponse> result = std::move(script_.front());
  script_.pop_front();
  if (result && result->message.id.empty()) {
    result->message.id = make_id("msg");
  }
  return result;
}

std::size_t ScriptedModel::calls() const {
  std::lock_guard lock(mutex_);
  return calls_;
}

}  // namespace freecoder::agent