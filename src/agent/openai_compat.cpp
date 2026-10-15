#include "freecoder/agent/openai_compat.hpp"

#include <cctype>
#include <string>
#include <utility>
#include <vector>

#include "freecoder/core/log.hpp"

namespace freecoder::agent {
namespace {

/// Extract a human-readable error from an OpenAI-style error body.
[[nodiscard]] std::string extract_error_message(const nlohmann::json& body) {
  if (body.contains("error")) {
    const auto& error = body.at("error");
    if (error.is_string()) {
      return error.get<std::string>();
    }
    if (error.is_object() && error.contains("message")) {
      return error.at("message").is_string() ? error.at("message").get<std::string>()
                                             : error.at("message").dump();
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
  long status = response.status;
  std::string detail = body;
  if (auto parsed = parse_json(body); parsed) {
    detail = extract_error_message(*parsed);
  }
  return core::fail(code_for_status(status), "HTTP " + std::to_string(status) + ": " + detail);
}

[[nodiscard]] FinishReason parse_finish_reason(const std::string& reason) {
  if (reason == "tool_calls" || reason == "function_call") {
    return FinishReason::ToolCalls;
  }
  if (reason == "length") {
    return FinishReason::Length;
  }
  if (reason == "error") {
    return FinishReason::Error;
  }
  return FinishReason::Stop;
}

/// Parse a `function.arguments` value: normally a JSON string, but some servers
/// send an object directly.
[[nodiscard]] nlohmann::json parse_arguments(const nlohmann::json& value) {
  if (value.is_string()) {
    try {
      return nlohmann::json::parse(value.get<std::string>());
    } catch (const nlohmann::json::exception&) {
      return value;  // keep the raw string on malformed JSON
    }
  }
  if (value.is_object()) {
    return value;
  }
  return nlohmann::json::object();
}

}  // namespace

// --- OpenAICompatConfig ------------------------------------------------------

std::string OpenAICompatConfig::completions_url() const {
  std::string url = base_url;
  while (!url.empty() && url.back() == '/') {
    url.pop_back();
  }
  if (url.ends_with("/chat/completions")) {
    return url;
  }
  return url + "/chat/completions";
}

// --- Encoding ----------------------------------------------------------------

std::string sanitize_tool_name(std::string_view id) {
  std::string name;
  name.reserve(id.size());
  for (char ch : id) {
    const auto uch = static_cast<unsigned char>(ch);
    if (std::isalnum(uch) != 0 || ch == '_' || ch == '-') {
      name.push_back(ch);
    } else {
      name.push_back('_');
    }
  }
  if (name.empty()) {
    name = "tool";
  }
  if (name.size() > 64) {
    name.resize(64);
  }
  return name;
}

nlohmann::json to_openai_messages(const std::vector<Message>& messages) {
  nlohmann::json out = nlohmann::json::array();
  for (const auto& message : messages) {
    nlohmann::json entry = nlohmann::json::object();
    entry["role"] = std::string(to_string(message.role));

    if (message.role == Role::Tool) {
      // Tool results: content plus the call id they answer.
      for (const auto& part : message.parts) {
        if (part.kind == Part::Kind::ToolResult) {
          entry["tool_call_id"] = part.tool_call_id;
          entry["content"] = part.result.dump();
        }
      }
      out.push_back(std::move(entry));
      continue;
    }

    const std::string text = message.text();
    if (!text.empty()) {
      entry["content"] = text;
    } else if (message.has_tool_calls()) {
      entry["content"] = nullptr;
    } else {
      entry["content"] = "";
    }

    if (message.has_tool_calls()) {
      nlohmann::json tool_calls = nlohmann::json::array();
      for (const auto& call : message.tool_calls()) {
        nlohmann::json tc = nlohmann::json::object();
        tc["id"] = call.id;
        tc["type"] = "function";
        tc["function"] = {
            {"name", sanitize_tool_name(call.name)},
            {"arguments", call.arguments.dump()},
        };
        tool_calls.push_back(std::move(tc));
      }
      entry["tool_calls"] = std::move(tool_calls);
    }
    out.push_back(std::move(entry));
  }
  return out;
}

ToolEncoding encode_tools(const std::vector<plugin::ToolDescriptor>& descriptors) {
  ToolEncoding encoding;
  std::unordered_map<std::string, int> used;
  for (const auto& descriptor : descriptors) {
    std::string wire = sanitize_tool_name(descriptor.id);
    // Disambiguate collisions deterministically.
    if (used.contains(wire)) {
      used[wire] += 1;
      wire = wire.substr(0, 64) + "_" + std::to_string(used[wire]);
    }
    used.emplace(wire, 0);
    encoding.wire_to_original[wire] = descriptor.id;

    nlohmann::json fn = nlohmann::json::object();
    fn["name"] = wire;
    fn["description"] = descriptor.description;
    fn["parameters"] = descriptor.input_schema.is_object() ? descriptor.input_schema
                                                           : nlohmann::json{{"type", "object"}};
    encoding.tools.push_back(nlohmann::json{{"type", "function"}, {"function", std::move(fn)}});
  }
  return encoding;
}

// --- Provider ----------------------------------------------------------------

OpenAICompatibleProvider::OpenAICompatibleProvider(OpenAICompatConfig config, HttpClient& http,
                                                   std::shared_ptr<core::EventBus> bus)
    : config_(std::move(config)), http_(http), bus_(std::move(bus)) {}

nlohmann::json OpenAICompatibleProvider::build_request_body(const GenerateRequest& request,
                                                            const ToolEncoding& tools) const {
  nlohmann::json body = nlohmann::json::object();
  body["model"] = !config_.model.empty() ? config_.model : request.model;
  body["messages"] = to_openai_messages(request.messages);
  if (!tools.tools.empty()) {
    body["tools"] = tools.tools;
    body["tool_choice"] = "auto";
  }
  if (config_.stream) {
    body["stream"] = true;
    if (config_.include_usage) {
      body["stream_options"] = {{"include_usage", true}};
    }
  }
  if (config_.temperature >= 0.0) {
    body["temperature"] = config_.temperature;
  }
  if (config_.top_p >= 0.0) {
    body["top_p"] = config_.top_p;
  }
  if (config_.max_tokens > 0) {
    body["max_tokens"] = config_.max_tokens;
  }
  // Caller-supplied options win.
  for (auto it = request.options.begin(); it != request.options.end(); ++it) {
    body[it.key()] = it.value();
  }
  return body;
}

core::Result<GenerateResponse> OpenAICompatibleProvider::parse_completion(
    const nlohmann::json& body,
    const std::unordered_map<std::string, std::string>& wire_to_original) {
  if (body.contains("error")) {
    return core::fail(core::ErrorCode::Internal, "model error: " + extract_error_message(body));
  }
  if (!body.contains("choices") || !body.at("choices").is_array() || body.at("choices").empty()) {
    return core::fail(core::ErrorCode::Internal, "response contained no choices");
  }

  const auto& choice = body.at("choices").at(0);
  const auto& message = choice.value("message", nlohmann::json::object());

  std::vector<Part> parts;
  const std::string content = message.value("content", std::string{});
  if (!content.empty()) {
    parts.push_back(Part::make_text(content));
  }
  for (const auto& tc : message.value("tool_calls", nlohmann::json::array())) {
    const std::string wire =
        tc.value("function", nlohmann::json::object()).value("name", std::string{});
    std::string name = wire;
    if (auto it = wire_to_original.find(wire); it != wire_to_original.end()) {
      name = it->second;
    }
    const nlohmann::json arguments =
        parse_arguments(tc.value("function", nlohmann::json::object())
                            .value("arguments", nlohmann::json::object()));
    parts.push_back(Part::make_tool_call(tc.value("id", std::string{}), name, arguments));
  }

  GenerateResponse response;
  response.message = Message::assistant(std::move(parts), message.value("model", std::string{}));
  response.message.id = make_id("msg");
  response.finish_reason = parse_finish_reason(choice.value("finish_reason", std::string("stop")));

  const auto usage = body.value("usage", nlohmann::json::object());
  response.prompt_tokens = usage.value("prompt_tokens", 0);
  response.completion_tokens = usage.value("completion_tokens", 0);
  return response;
}

namespace {

/// Accumulates an SSE stream into a single assistant message.
class StreamAccumulator {
 public:
  StreamAccumulator(std::unordered_map<std::string, std::string> wire_to_original,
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

  /// The raw bytes received so far (used to recover an error body).
  [[nodiscard]] const std::string& buffered() const noexcept { return raw_; }

  [[nodiscard]] bool saw_data() const noexcept { return saw_data_; }

  [[nodiscard]] core::Result<GenerateResponse> finish() {
    std::vector<Part> parts;
    if (!text_.empty()) {
      parts.push_back(Part::make_text(text_));
    }
    // Emit tool calls in index order.
    for (auto& [index, call] : tool_calls_) {
      std::string name = call.name;
      if (auto it = wire_to_original_.find(call.name); it != wire_to_original_.end()) {
        name = it->second;
      }
      nlohmann::json arguments = nlohmann::json::object();
      if (!call.arguments.empty()) {
        try {
          arguments = nlohmann::json::parse(call.arguments);
        } catch (const nlohmann::json::exception&) {
          arguments = call.arguments;
        }
      }
      parts.push_back(Part::make_tool_call(call.id, name, arguments));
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
  struct PartialCall {
    std::string id;
    std::string name;
    std::string arguments;
  };

  void handle_line(const std::string& line) {
    if (line.empty() || line.front() == ':') {
      return;  // comment / keep-alive, e.g. ": OPENROUTER PROCESSING"
    }
    if (!line.starts_with("data:")) {
      return;
    }
    std::string payload = line.substr(5);
    while (!payload.empty() && payload.front() == ' ') {
      payload.erase(payload.begin());
    }
    if (payload == "[DONE]") {
      done_ = true;
      return;
    }
    nlohmann::json chunk;
    try {
      chunk = nlohmann::json::parse(payload);
    } catch (const nlohmann::json::exception&) {
      return;  // ignore malformed chunks
    }
    saw_data_ = true;
    apply_chunk(chunk);
  }

  void apply_chunk(const nlohmann::json& chunk) {
    if (chunk.contains("error")) {
      error_ = extract_error_message(chunk);
      return;
    }
    if (chunk.contains("model") && chunk.at("model").is_string()) {
      model_ = chunk.at("model").get<std::string>();
    }
    if (chunk.contains("usage") && chunk.at("usage").is_object()) {
      prompt_tokens_ = chunk.at("usage").value("prompt_tokens", prompt_tokens_);
      completion_tokens_ = chunk.at("usage").value("completion_tokens", completion_tokens_);
    }
    if (!chunk.contains("choices") || !chunk.at("choices").is_array() ||
        chunk.at("choices").empty()) {
      return;
    }
    const auto& choice = chunk.at("choices").at(0);
    if (choice.contains("finish_reason") && !choice.at("finish_reason").is_null()) {
      finish_reason_ = parse_finish_reason(choice.at("finish_reason").get<std::string>());
    }
    const auto delta = choice.value("delta", nlohmann::json::object());
    if (delta.contains("content") && delta.at("content").is_string()) {
      const std::string piece = delta.at("content").get<std::string>();
      text_ += piece;
      if (bus_) {
        bus_->publish(core::Event{"model.delta", {{"text", piece}}});
      }
    }
    if (delta.contains("tool_calls") && delta.at("tool_calls").is_array()) {
      for (const auto& tc : delta.at("tool_calls")) {
        const int index = tc.value("index", 0);
        auto& partial = tool_calls_[index];
        if (tc.contains("id") && tc.at("id").is_string()) {
          partial.id = tc.at("id").get<std::string>();
        }
        const auto fn = tc.value("function", nlohmann::json::object());
        if (fn.contains("name") && fn.at("name").is_string()) {
          partial.name += fn.at("name").get<std::string>();
        }
        if (fn.contains("arguments") && fn.at("arguments").is_string()) {
          partial.arguments += fn.at("arguments").get<std::string>();
        }
      }
    }
  }

  std::unordered_map<std::string, std::string> wire_to_original_;
  std::shared_ptr<core::EventBus> bus_;
  std::string raw_;
  std::string buffer_;
  std::string text_;
  std::map<int, PartialCall> tool_calls_;
  std::string model_;
  FinishReason finish_reason_ = FinishReason::Stop;
  int prompt_tokens_ = 0;
  int completion_tokens_ = 0;
  bool saw_data_ = false;
  bool done_ = false;
  std::string error_;
};

}  // namespace

core::Result<GenerateResponse> OpenAICompatibleProvider::generate(
    const GenerateRequest& request, core::CancellationToken cancellation) {
  const ToolEncoding tools = encode_tools(request.tools);
  const nlohmann::json body = build_request_body(request, tools);

  HttpRequest http_request;
  http_request.method = "POST";
  http_request.url = config_.completions_url();
  http_request.timeout = config_.timeout;
  http_request.headers.push_back({"Content-Type", "application/json"});
  http_request.headers.push_back(
      {"Accept", config_.stream ? "text/event-stream" : "application/json"});
  if (!config_.api_key.empty()) {
    http_request.headers.push_back({"Authorization", "Bearer " + config_.api_key});
  }
  if (!config_.organization.empty()) {
    http_request.headers.push_back({"OpenAI-Organization", config_.organization});
  }
  for (const auto& [name, value] : config_.extra_headers) {
    http_request.headers.push_back({name, value});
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
    return parse_completion(*parsed, tools.wire_to_original);
  }

  StreamAccumulator accumulator(tools.wire_to_original, bus_);
  auto sink = [&accumulator](std::string_view chunk) -> bool {
    accumulator.feed(chunk);
    return true;
  };
  auto response = http_.perform(http_request, sink, cancellation);
  if (!response) {
    return std::unexpected(response.error());
  }
  if (!response->ok()) {
    // The sink consumed the body; recover it for the error message.
    return http_failure(*response, accumulator.buffered());
  }
  return accumulator.finish();
}

// --- Factories ---------------------------------------------------------------

OpenAICompatConfig openrouter_config(std::string api_key, std::string model) {
  OpenAICompatConfig config;
  config.id = "openrouter";
  config.base_url = "https://openrouter.ai/api/v1";
  config.api_key = std::move(api_key);
  config.model = std::move(model);
  config.stream = true;
  config.include_usage = true;
  // Recommended attribution headers (safe to send; optional for OpenRouter).
  config.extra_headers["HTTP-Referer"] = "https://github.com/lainlives/freecoder";
  config.extra_headers["X-Title"] = "freecoder";
  return config;
}

OpenAICompatConfig llama_server_config(std::string base_url, std::string model) {
  OpenAICompatConfig config;
  config.id = "llama-server";
  config.base_url = std::move(base_url);
  config.model = std::move(model);
  config.stream = true;
  config.include_usage = false;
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

core::Result<OpenAICompatConfig> openai_config_from(const core::Config& config,
                                                    std::string_view provider) {
  std::string selected(provider);
  if (selected.empty()) {
    selected = lookup<std::string>(config, "model.provider").value_or("openai");
  }

  std::string api_key = lookup<std::string>(config, "model.api_key").value_or("");
  const std::string model = lookup<std::string>(config, "model.name")
                                .value_or(lookup<std::string>(config, "model.model").value_or(""));

  OpenAICompatConfig result;
  if (selected == "openrouter" || selected == "open-router") {
    result = openrouter_config(api_key, model);
  } else if (selected == "llama" || selected == "llama-server" || selected == "llamacpp" ||
             selected == "llama.cpp") {
    const std::string base =
        lookup<std::string>(config, "model.base_url").value_or("http://127.0.0.1:8080/v1");
    result = llama_server_config(base, model);
  } else {
    result.id = selected;
    result.base_url = lookup<std::string>(config, "model.base_url").value_or(result.base_url);
    result.api_key = api_key;
    result.model = model;
  }

  // Apply overrides that make sense for every provider.
  if (auto url = lookup<std::string>(config, "model.base_url"); url && !url->empty()) {
    result.base_url = *url;
  }
  if (api_key.empty()) {
    api_key = result.api_key;
  }
  result.api_key = api_key;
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
  if (auto headers = config.find("model.headers"); headers && headers->is_object()) {
    for (auto it = headers->begin(); it != headers->end(); ++it) {
      if (it.value().is_string()) {
        result.extra_headers[it.key()] = it.value().get<std::string>();
      }
    }
  }

  if (result.model.empty()) {
    return core::fail(core::ErrorCode::FailedPrecondition,
                      "no model name configured (set model.name)");
  }
  return result;
}

}  // namespace freecoder::agent