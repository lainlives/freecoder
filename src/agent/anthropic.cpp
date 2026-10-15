#include "freecoder/agent/anthropic.hpp"

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "freecoder/agent/openai_compat.hpp"  // sanitize_tool_name

namespace freecoder::agent {
namespace {

[[nodiscard]] std::string extract_error(const nlohmann::json& body) {
  if (body.contains("error")) {
    const auto& error = body.at("error");
    if (error.is_object() && error.contains("message")) {
      return error.at("message").is_string() ? error.at("message").get<std::string>()
                                             : error.at("message").dump();
    }
    if (error.is_string()) {
      return error.get<std::string>();
    }
  }
  return body.dump();
}

[[nodiscard]] core::ErrorCode code_for_status(long status) {
  if (status == 401 || status == 403) {
    return core::ErrorCode::Unauthenticated;
  }
  if (status == 404) {
    return core::ErrorCode::NotFound;
  }
  if (status == 429) {
    return core::ErrorCode::ResourceExhausted;
  }
  if (status >= 500) {
    return core::ErrorCode::Unavailable;
  }
  return core::ErrorCode::InvalidArgument;
}

[[nodiscard]] core::Result<nlohmann::json> parse_json(const std::string& text) {
  try {
    return nlohmann::json::parse(text);
  } catch (const nlohmann::json::exception& e) {
    return core::fail(core::ErrorCode::Internal, std::string("invalid JSON response: ") + e.what());
  }
}

[[nodiscard]] core::Result<GenerateResponse> http_failure(const HttpResponse& response,
                                                          const std::string& body) {
  std::string detail = body;
  if (auto parsed = parse_json(body); parsed) {
    detail = extract_error(*parsed);
  }
  return core::fail(code_for_status(response.status),
                    "HTTP " + std::to_string(response.status) + ": " + detail);
}

[[nodiscard]] FinishReason parse_stop_reason(const std::string& reason) {
  if (reason == "tool_use") {
    return FinishReason::ToolCalls;
  }
  if (reason == "max_tokens") {
    return FinishReason::Length;
  }
  if (reason == "refusal") {
    return FinishReason::Error;
  }
  return FinishReason::Stop;
}

}  // namespace

std::string AnthropicConfig::messages_url() const {
  std::string url = base_url;
  while (!url.empty() && url.back() == '/') {
    url.pop_back();
  }
  if (url.ends_with("/messages")) {
    return url;
  }
  return url + "/messages";
}

// --- Encoding ----------------------------------------------------------------

AnthropicToolEncoding encode_anthropic_tools(
    const std::vector<plugin::ToolDescriptor>& descriptors) {
  AnthropicToolEncoding encoding;
  std::unordered_map<std::string, int> used;
  for (const auto& descriptor : descriptors) {
    std::string wire = sanitize_tool_name(descriptor.id);
    if (used.contains(wire)) {
      used[wire] += 1;
      wire = wire.substr(0, 64) + "_" + std::to_string(used[wire]);
    }
    used.emplace(wire, 0);
    encoding.wire_to_original[wire] = descriptor.id;

    nlohmann::json tool = nlohmann::json::object();
    tool["name"] = wire;
    tool["description"] = descriptor.description;
    tool["input_schema"] = descriptor.input_schema.is_object() ? descriptor.input_schema
                                                               : nlohmann::json{{"type", "object"}};
    encoding.tools.push_back(std::move(tool));
  }
  return encoding;
}

nlohmann::json to_anthropic_messages(const std::vector<Message>& messages,
                                     std::string& system_out) {
  nlohmann::json out = nlohmann::json::array();

  for (std::size_t i = 0; i < messages.size(); ++i) {
    const Message& message = messages[i];

    if (message.role == Role::System) {
      const std::string text = message.text();
      if (!text.empty()) {
        if (!system_out.empty()) {
          system_out += "\n\n";
        }
        system_out += text;
      }
      continue;
    }

    if (message.role == Role::Tool) {
      // Merge this and all following tool messages into one user turn.
      nlohmann::json blocks = nlohmann::json::array();
      std::size_t j = i;
      for (; j < messages.size() && messages[j].role == Role::Tool; ++j) {
        for (const auto& part : messages[j].parts) {
          if (part.kind != Part::Kind::ToolResult) {
            continue;
          }
          nlohmann::json block = nlohmann::json::object();
          block["type"] = "tool_result";
          block["tool_use_id"] = part.tool_call_id;
          block["content"] = part.result.dump();
          if (part.is_error) {
            block["is_error"] = true;
          }
          blocks.push_back(std::move(block));
        }
      }
      i = j - 1;
      out.push_back(nlohmann::json{{"role", "user"}, {"content", std::move(blocks)}});
      continue;
    }

    // User and assistant.
    nlohmann::json blocks = nlohmann::json::array();
    const std::string text = message.text();
    if (!text.empty()) {
      blocks.push_back(nlohmann::json{{"type", "text"}, {"text", text}});
    }
    for (const auto& call : message.tool_calls()) {
      blocks.push_back(nlohmann::json{
          {"type", "tool_use"},
          {"id", call.id},
          {"name", sanitize_tool_name(call.name)},
          {"input", call.arguments},
      });
    }
    if (blocks.empty()) {
      continue;  // skip empty turns
    }
    out.push_back(nlohmann::json{
        {"role", message.role == Role::Assistant ? "assistant" : "user"},
        {"content", std::move(blocks)},
    });
  }

  return out;
}

// --- Provider ----------------------------------------------------------------

AnthropicProvider::AnthropicProvider(AnthropicConfig config, HttpClient& http,
                                     std::shared_ptr<core::EventBus> bus)
    : config_(std::move(config)), http_(http), bus_(std::move(bus)) {}

nlohmann::json AnthropicProvider::build_request_body(const GenerateRequest& request,
                                                     const AnthropicToolEncoding& tools) const {
  std::string system;
  nlohmann::json body = nlohmann::json::object();
  body["model"] = !config_.model.empty() ? config_.model : request.model;
  body["max_tokens"] =
      config_.max_tokens > 0 ? config_.max_tokens : request.options.value("max_tokens", 4096);
  body["messages"] = to_anthropic_messages(request.messages, system);
  if (!system.empty()) {
    body["system"] = system;
  }
  if (!tools.tools.empty()) {
    body["tools"] = tools.tools;
  }
  if (config_.stream) {
    body["stream"] = true;
  }
  if (config_.temperature >= 0.0) {
    body["temperature"] = config_.temperature;
  }
  if (config_.top_p >= 0.0) {
    body["top_p"] = config_.top_p;
  }
  for (auto it = request.options.begin(); it != request.options.end(); ++it) {
    body[it.key()] = it.value();
  }
  return body;
}

core::Result<GenerateResponse> AnthropicProvider::parse_message(
    const nlohmann::json& body,
    const std::unordered_map<std::string, std::string>& wire_to_original) {
  if (body.contains("error")) {
    return core::fail(core::ErrorCode::Internal, "model error: " + extract_error(body));
  }
  if (!body.contains("content") || !body.at("content").is_array()) {
    return core::fail(core::ErrorCode::Internal, "response contained no content blocks");
  }

  std::vector<Part> parts;
  for (const auto& block : body.at("content")) {
    const std::string type = block.value("type", std::string{});
    if (type == "text") {
      const std::string text = block.value("text", std::string{});
      if (!text.empty()) {
        parts.push_back(Part::make_text(text));
      }
    } else if (type == "tool_use") {
      const std::string wire = block.value("name", std::string{});
      std::string name = wire;
      if (auto it = wire_to_original.find(wire); it != wire_to_original.end()) {
        name = it->second;
      }
      parts.push_back(Part::make_tool_call(block.value("id", std::string{}), name,
                                           block.value("input", nlohmann::json::object())));
    }
  }

  GenerateResponse response;
  response.message = Message::assistant(std::move(parts), body.value("model", std::string{}));
  response.message.id = make_id("msg");
  response.finish_reason = parse_stop_reason(body.value("stop_reason", std::string("end_turn")));

  const auto usage = body.value("usage", nlohmann::json::object());
  response.prompt_tokens = usage.value("input_tokens", 0);
  response.completion_tokens = usage.value("output_tokens", 0);
  return response;
}

namespace {

/// Accumulates Anthropic SSE events into a single assistant message.
class AnthropicStreamAccumulator {
 public:
  AnthropicStreamAccumulator(std::unordered_map<std::string, std::string> wire_to_original,
                             std::shared_ptr<core::EventBus> bus)
      : wire_to_original_(std::move(wire_to_original)), bus_(std::move(bus)) {}

  void feed(std::string_view chunk) {
    raw_.append(chunk);
    buffer_.append(chunk);
    std::size_t pos = 0;
    while (true) {
      const auto nl = buffer_.find('\n', pos);
      if (nl == std::string::npos) {
        break;
      }
      std::string line = buffer_.substr(pos, nl - pos);
      pos = nl + 1;
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      handle_line(line);
    }
    buffer_.erase(0, pos);
  }

  [[nodiscard]] const std::string& buffered() const noexcept { return raw_; }

  [[nodiscard]] core::Result<GenerateResponse> finish() {
    if (!error_.empty()) {
      return core::fail(core::ErrorCode::Internal, "stream error: " + error_);
    }
    std::vector<Part> parts;
    for (auto& [index, block] : blocks_) {
      if (block.type == "text") {
        if (!block.text.empty()) {
          parts.push_back(Part::make_text(block.text));
        }
      } else if (block.type == "tool_use") {
        std::string name = block.name;
        if (auto it = wire_to_original_.find(block.name); it != wire_to_original_.end()) {
          name = it->second;
        }
        nlohmann::json input = nlohmann::json::object();
        if (!block.json.empty()) {
          try {
            input = nlohmann::json::parse(block.json);
          } catch (const nlohmann::json::exception&) {
            input = block.json;
          }
        }
        parts.push_back(Part::make_tool_call(block.id, name, input));
      }
    }

    GenerateResponse response;
    response.message = Message::assistant(std::move(parts), model_);
    response.message.id = make_id("msg");
    response.finish_reason = finish_reason_;
    response.prompt_tokens = prompt_tokens_;
    response.completion_tokens = completion_tokens_;
    return response;
  }

 private:
  struct Block {
    std::string type;
    std::string id;
    std::string name;
    std::string text;
    std::string json;
  };

  void handle_line(const std::string& line) {
    if (line.empty() || line.front() == ':') {
      return;
    }
    if (!line.starts_with("data:")) {
      return;  // ignore "event:" and other fields; data carries the type
    }
    std::string payload = line.substr(5);
    while (!payload.empty() && payload.front() == ' ') {
      payload.erase(payload.begin());
    }
    if (payload == "[DONE]") {
      return;
    }
    nlohmann::json event;
    try {
      event = nlohmann::json::parse(payload);
    } catch (const nlohmann::json::exception&) {
      return;
    }
    apply(event);
  }

  void apply(const nlohmann::json& event) {
    const std::string type = event.value("type", std::string{});
    if (type == "message_start") {
      const auto message = event.value("message", nlohmann::json::object());
      model_ = message.value("model", model_);
      const auto usage = message.value("usage", nlohmann::json::object());
      prompt_tokens_ = usage.value("input_tokens", prompt_tokens_);
    } else if (type == "content_block_start") {
      const int index = event.value("index", 0);
      const auto content = event.value("content_block", nlohmann::json::object());
      Block block;
      block.type = content.value("type", std::string("text"));
      block.id = content.value("id", std::string{});
      block.name = content.value("name", std::string{});
      block.text = content.value("text", std::string{});
      blocks_[index] = std::move(block);
    } else if (type == "content_block_delta") {
      const int index = event.value("index", 0);
      const auto delta = event.value("delta", nlohmann::json::object());
      const std::string delta_type = delta.value("type", std::string{});
      auto& block = blocks_[index];
      if (delta_type == "text_delta") {
        const std::string piece = delta.value("text", std::string{});
        block.text += piece;
        if (bus_) {
          bus_->publish(core::Event{"model.delta", {{"text", piece}}});
        }
      } else if (delta_type == "input_json_delta") {
        block.json += delta.value("partial_json", std::string{});
      }
    } else if (type == "message_delta") {
      const auto delta = event.value("delta", nlohmann::json::object());
      if (delta.contains("stop_reason") && !delta.at("stop_reason").is_null()) {
        finish_reason_ = parse_stop_reason(delta.at("stop_reason").get<std::string>());
      }
      const auto usage = event.value("usage", nlohmann::json::object());
      completion_tokens_ = usage.value("output_tokens", completion_tokens_);
    } else if (type == "error") {
      const auto error = event.value("error", nlohmann::json::object());
      error_ = error.value("message", std::string("unknown stream error"));
    }
  }

  std::unordered_map<std::string, std::string> wire_to_original_;
  std::shared_ptr<core::EventBus> bus_;
  std::string raw_;
  std::string buffer_;
  std::map<int, Block> blocks_;
  std::string model_;
  FinishReason finish_reason_ = FinishReason::Stop;
  int prompt_tokens_ = 0;
  int completion_tokens_ = 0;
  std::string error_;
};

}  // namespace

core::Result<GenerateResponse> AnthropicProvider::generate(const GenerateRequest& request,
                                                           core::CancellationToken cancellation) {
  const AnthropicToolEncoding tools = encode_anthropic_tools(request.tools);
  const nlohmann::json body = build_request_body(request, tools);

  HttpRequest http_request;
  http_request.method = "POST";
  http_request.url = config_.messages_url();
  http_request.timeout = config_.timeout;
  http_request.headers.push_back({"Content-Type", "application/json"});
  http_request.headers.push_back(
      {"Accept", config_.stream ? "text/event-stream" : "application/json"});
  http_request.headers.push_back({"anthropic-version", config_.anthropic_version});
  if (!config_.api_key.empty()) {
    http_request.headers.push_back({"x-api-key", config_.api_key});
  }
  http_request.body = body.dump();

  if (!config_.stream) {
    auto response = http_.perform(http_request, {}, cancellation);
    if (!response) {
      return std::unexpected(response.error());
    }
    if (!response->ok()) {
      return http_failure(*response, response->body);
    }
    auto parsed = parse_json(response->body);
    if (!parsed) {
      return std::unexpected(parsed.error());
    }
    return parse_message(*parsed, tools.wire_to_original);
  }

  AnthropicStreamAccumulator accumulator(tools.wire_to_original, bus_);
  auto sink = [&accumulator](std::string_view chunk) -> bool {
    accumulator.feed(chunk);
    return true;
  };
  auto response = http_.perform(http_request, sink, cancellation);
  if (!response) {
    return std::unexpected(response.error());
  }
  if (!response->ok()) {
    return http_failure(*response, accumulator.buffered());
  }
  return accumulator.finish();
}

// --- Factories ---------------------------------------------------------------

AnthropicConfig anthropic_config(std::string api_key, std::string model) {
  AnthropicConfig config;
  config.id = "anthropic";
  config.base_url = "https://api.anthropic.com/v1";
  config.api_key = std::move(api_key);
  config.model = std::move(model);
  config.max_tokens = 4096;
  config.stream = true;
  return config;
}

namespace {

template <class T>
[[nodiscard]] std::optional<T> lookup(const core::Config& config, std::string_view path) {
  auto node = config.find(path);
  if (!node) {
    return std::nullopt;
  }
  try {
    return node->get<T>();
  } catch (const nlohmann::json::exception&) {
    return std::nullopt;
  }
}

}  // namespace

core::Result<AnthropicConfig> anthropic_config_from(const core::Config& config,
                                                    std::string_view /*provider*/) {
  AnthropicConfig result =
      anthropic_config(lookup<std::string>(config, "model.api_key").value_or(""),
                       lookup<std::string>(config, "model.name")
                           .value_or(lookup<std::string>(config, "model.model").value_or("")));
  if (auto url = lookup<std::string>(config, "model.base_url"); url && !url->empty()) {
    result.base_url = *url;
  }
  if (auto stream = lookup<bool>(config, "model.stream")) {
    result.stream = *stream;
  }
  if (auto temperature = lookup<double>(config, "model.temperature")) {
    result.temperature = *temperature;
  }
  if (auto top_p = lookup<double>(config, "model.top_p")) {
    result.top_p = *top_p;
  }
  if (auto max_tokens = lookup<int>(config, "model.max_tokens")) {
    result.max_tokens = *max_tokens;
  }
  if (auto timeout = lookup<int>(config, "model.timeout_ms")) {
    result.timeout = std::chrono::milliseconds(*timeout);
  }
  if (result.model.empty()) {
    return core::fail(core::ErrorCode::FailedPrecondition,
                      "no model name configured (set model.name)");
  }
  return result;
}

}  // namespace freecoder::agent