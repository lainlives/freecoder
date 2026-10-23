#include "freecoder/tui/backends.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "freecoder/agent/agent.hpp"
#include "freecoder/agent/message.hpp"
#include "freecoder/agent/model_catalog.hpp"
#include "freecoder/agent/provider.hpp"
#include "freecoder/agent/registry.hpp"
#include "freecoder/agent/transport.hpp"
#include "freecoder/core/event.hpp"
#include "freecoder/sdk/client.hpp"
#include "freecoder/server/client.hpp"

namespace freecoder::tui {
namespace {

using nlohmann::json;

/// Append a human-readable rendering of a message to `lines`. Tool results that
/// carry a `diff` field are rendered as a colourised diff.
void append_message(std::vector<StyledLine>& lines, const agent::Message& message) {
  LineStyle role_style = LineStyle::Plain;
  if (message.role == agent::Role::User) {
    role_style = LineStyle::User;
  } else if (message.role == agent::Role::Assistant) {
    role_style = LineStyle::Assistant;
  }
  std::string line = std::string(agent::to_string(message.role)) + ": ";
  const std::string text = message.text();
  if (!text.empty()) {
    line += text;
  }
  for (const auto& call : message.tool_calls()) {
    line += "[tool " + call.name + " " + call.arguments.dump() + "]";
  }
  lines.emplace_back(std::move(line), role_style);

  for (const auto& part : message.parts) {
    if (part.kind != agent::Part::Kind::ToolResult) {
      continue;
    }
    std::string diff;
    if (part.result.is_object() && part.result.contains("diff") &&
        part.result.at("diff").is_string()) {
      diff = part.result.at("diff").get<std::string>();
    }
    if (!diff.empty()) {
      lines.emplace_back("- " + part.tool_name + (part.is_error ? " (error)" : ""), LineStyle::Dim);
      for (auto& styled : render_diff(diff)) {
        lines.push_back(std::move(styled));
      }
    } else {
      lines.emplace_back("[result " + part.tool_name + " " + part.result.dump() +
                             (part.is_error ? " ERROR" : "") + "]",
                         part.is_error ? LineStyle::Error : LineStyle::Tool);
    }
  }
}

/// One-line preview of a pinned message's text. `message` is the JSON
/// round-trip of an `agent::Message` (see `agent::to_json`).
[[nodiscard]] std::string pinned_preview(const json& message, std::size_t max_chars = 72) {
  std::string text;
  if (message.is_object()) {
    for (const auto& part : message.value("parts", json::array())) {
      if (part.is_object() && part.value("kind", std::string{}) == "text") {
        text += part.value("text", std::string{});
      }
    }
  }
  std::replace(text.begin(), text.end(), '\n', ' ');
  if (text.size() > max_chars) {
    text = text.substr(0, max_chars) + "...";
  }
  return text;
}

// --- Setting helpers ---------------------------------------------------------

/// Render a todo list (`[{content, status, priority}]`) as display lines.
[[nodiscard]] std::vector<std::string> format_todo_lines(const json& todos) {
  std::vector<std::string> lines;
  if (!todos.is_array() || todos.empty()) {
    lines.emplace_back("(no todos)");
    return lines;
  }
  for (const auto& item : todos) {
    const std::string status = item.value("status", std::string{"pending"});
    std::string marker = "[ ]";
    if (status == "completed") {
      marker = "[x]";
    } else if (status == "in_progress") {
      marker = "[~]";
    } else if (status == "cancelled") {
      marker = "[-]";
    }
    std::string line = marker + " " + item.value("content", std::string{});
    const std::string priority = item.value("priority", std::string{});
    if (!priority.empty()) {
      line += "  (" + priority + ")";
    }
    lines.push_back(std::move(line));
  }
  return lines;
}

/// Render a config value (or the prototype default) as a string.
[[nodiscard]] std::string read_setting(const core::Config& config, const Setting& prototype) {
  auto node = config.find(prototype.key);
  if (!node) {
    return prototype.value;
  }
  if (node->is_string()) {
    return node->get<std::string>();
  }
  if (node->is_boolean()) {
    return node->get<bool>() ? "true" : "false";
  }
  if (node->is_number_integer()) {
    return std::to_string(node->get<long long>());
  }
  if (node->is_number_float()) {
    std::ostringstream stream;
    stream << node->get<double>();
    return stream.str();
  }
  return node->dump();
}

/// The menu's setting prototypes for the local engine.
[[nodiscard]] std::vector<Setting> local_catalog() {
  return {
      Setting{"model.provider",
              "Provider",
              "openai",
              SettingKind::Enum,
              {"openrouter", "openai", "anthropic", "llama", "llamacpp"},
              "Model provider backend."},
      Setting{
          "model.name", "Model", "", SettingKind::Text, {}, "Model id, e.g. openai/gpt-4o-mini."},
      Setting{"model.base_url",
              "Base URL",
              "",
              SettingKind::Text,
              {},
              "Override the provider endpoint."},
      Setting{"model.api_key",
              "API key",
              "",
              SettingKind::Text,
              {},
              "Bearer token (OPENROUTER_API_KEY).",
              true},
      Setting{"model.temperature",
              "Temperature",
              "",
              SettingKind::Decimal,
              {},
              "Sampling temperature (0-2; leave unset for the model default)."},
      Setting{"model.top_p",
              "Top P",
              "",
              SettingKind::Decimal,
              {},
              "Nucleus sampling probability (0-1)."},
      Setting{"model.max_tokens",
              "Max tokens",
              "",
              SettingKind::Integer,
              {},
              "Maximum completion tokens per request."},
      Setting{"model.stream",
              "Stream",
              "false",
              SettingKind::Boolean,
              {},
              "Stream responses as they are generated (SSE)."},
      Setting{"model.timeout_ms",
              "Timeout (ms)",
              "120000",
              SettingKind::Integer,
              {},
              "Request timeout in milliseconds."},
      Setting{"log.level",
              "Log level",
              "info",
              SettingKind::Enum,
              {"trace", "debug", "info", "warn", "error"},
              "Engine log verbosity."},
  };
}

/// Parse a textual value into JSON according to its setting kind.
[[nodiscard]] bool parse_typed(SettingKind kind, const std::string& text, json& out,
                               std::string& error) {
  switch (kind) {
    case SettingKind::Text:
    case SettingKind::Enum:
      out = text;
      return true;
    case SettingKind::Boolean: {
      std::string lowered = text;
      for (char& c : lowered) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      }
      out = lowered == "true" || lowered == "1" || lowered == "on" || lowered == "yes";
      return true;
    }
    case SettingKind::Integer:
      try {
        out = std::stoll(text);
        return true;
      } catch (const std::exception&) {
        error = "expected an integer, got '" + text + "'";
        return false;
      }
    case SettingKind::Decimal:
      try {
        out = std::stod(text);
        return true;
      } catch (const std::exception&) {
        error = "expected a number, got '" + text + "'";
        return false;
      }
  }
  return false;
}

/// Assign `value` at the dotted `path`, creating intermediate objects.
void set_nested(json& target, const std::string& path, json value) {
  const auto dot = path.find('.');
  if (dot == std::string::npos) {
    target[path] = std::move(value);
    return;
  }
  const std::string head = path.substr(0, dot);
  const std::string rest = path.substr(dot + 1);
  if (!target.contains(head) || !target[head].is_object()) {
    target[head] = json::object();
  }
  set_nested(target[head], rest, std::move(value));
}

/// The default endpoint for a provider kind, or "" when there is none.
[[nodiscard]] std::string default_endpoint(std::string_view provider) {
  if (provider == "openrouter" || provider == "open-router") {
    return "https://openrouter.ai/api/v1";
  }
  if (provider == "openai") {
    return "https://api.openai.com/v1";
  }
  if (provider == "anthropic") {
    return "https://api.anthropic.com";
  }
  if (provider == "llama" || provider == "llama-server") {
    return "http://127.0.0.1:8080/v1";
  }
  return {};
}

/// Read a string config value, or "" when absent/mistyped.
[[nodiscard]] std::string string_config(const core::Config& config, std::string_view path) {
  auto node = config.find(path);
  if (!node || !node->is_string()) {
    return {};
  }
  return node->get<std::string>();
}

/// Build a `Setting` list from a server `/v1/config` document (read-only).
[[nodiscard]] std::vector<Setting> remote_catalog(const json& config) {
  const auto text_of = [&](const char* key, const std::string& fallback) {
    if (!config.contains(key) || config.at(key).is_null()) {
      return fallback;
    }
    return config.at(key).is_string() ? config.at(key).get<std::string>() : config.at(key).dump();
  };
  std::vector<Setting> settings;
  settings.push_back(Setting{"model.provider",
                             "Provider",
                             text_of("provider", "openai"),
                             SettingKind::Text,
                             {},
                             "Configured on the server."});
  settings.push_back(Setting{"model.name",
                             "Model",
                             text_of("model", ""),
                             SettingKind::Text,
                             {},
                             "Configured on the server."});
  settings.push_back(Setting{"model.base_url",
                             "Base URL",
                             text_of("base_url", ""),
                             SettingKind::Text,
                             {},
                             "Configured on the server."});
  settings.push_back(Setting{"model.temperature",
                             "Temperature",
                             text_of("temperature", ""),
                             SettingKind::Text,
                             {},
                             "Configured on the server."});
  settings.push_back(Setting{"model.top_p",
                             "Top P",
                             text_of("top_p", ""),
                             SettingKind::Text,
                             {},
                             "Configured on the server."});
  settings.push_back(Setting{"model.max_tokens",
                             "Max tokens",
                             text_of("max_tokens", ""),
                             SettingKind::Text,
                             {},
                             "Configured on the server."});
  settings.push_back(Setting{"model.stream",
                             "Stream",
                             text_of("stream", "false"),
                             SettingKind::Text,
                             {},
                             "Configured on the server."});
  settings.push_back(Setting{"log.level",
                             "Log level",
                             text_of("log_level", ""),
                             SettingKind::Text,
                             {},
                             "Configured on the server."});
  return settings;
}

class LocalBackend final : public Backend {
 public:
  LocalBackend(sdk::Client& client, agent::HttpClient* http, std::size_t max_fallbacks)
      : client_(client), http_(http), max_fallbacks_(max_fallbacks) {
    rebuild();
  }

  [[nodiscard]] std::string describe() const override {
    if (provider_ == nullptr) {
      return "local | no provider configured (open /config)";
    }
    std::string summary = "local | " + provider_kind_;
    if (!model_.empty()) {
      summary += " | " + model_;
    }
    return summary;
  }

  [[nodiscard]] std::vector<std::string> list_tools() override {
    std::vector<std::string> lines;
    for (const auto& descriptor : client_.tools().list()) {
      lines.push_back(descriptor.id + "  " + descriptor.name);
    }
    if (lines.empty()) {
      lines.push_back("(no tools)");
    }
    return lines;
  }

  [[nodiscard]] std::vector<std::string> list_models() override {
    std::vector<std::string> lines;
    for (const auto& info : agent::ModelRegistry::with_defaults().list()) {
      lines.push_back(info.id + "  [" + info.provider + "]");
    }
    return lines;
  }

  [[nodiscard]] std::vector<std::string> list_todos() override {
    auto result = client_.call_tool("todo.read", json::object());
    if (!result) {
      return {"(todo tools are not registered)"};
    }
    return format_todo_lines(result->output.value("todos", json::array()));
  }

  [[nodiscard]] std::vector<std::string> list_pinned() override {
    if (session_id_.empty()) {
      return {"(no active session)"};
    }
    auto store = client_.session_store();
    if (store == nullptr) {
      return {"(session store unavailable)"};
    }
    auto metadata = store->metadata(session_id_);
    if (!metadata) {
      return {"error: " + metadata.error().message()};
    }
    const json pinned = metadata->value("pinned_messages", json::array());
    if (!pinned.is_array() || pinned.empty()) {
      return {"(no pinned messages)"};
    }
    std::vector<std::string> lines;
    lines.emplace_back("pinned messages (injected before the latest user turn):");
    for (std::size_t index = 0; index < pinned.size(); ++index) {
      const json& entry = pinned.at(index);
      std::string line = "  [" + std::to_string(index) + "] ";
      if (!entry.is_object()) {
        line += "(invalid entry)";
      } else {
        line += entry.value("role", std::string{"message"});
        const std::string preview = pinned_preview(entry);
        if (!preview.empty()) {
          line += ": " + preview;
        }
      }
      lines.push_back(std::move(line));
    }
    return lines;
  }

  [[nodiscard]] std::vector<std::string> list_sessions() override {
    auto store = client_.session_store();
    if (store == nullptr) {
      return {"(session store unavailable)"};
    }
    auto sessions = store->list_sessions();
    if (!sessions) {
      return {"error: " + sessions.error().message()};
    }
    if (sessions->empty()) {
      return {"(no sessions yet)"};
    }
    std::vector<std::string> lines;
    lines.push_back("sessions (newest first) — /sessions <id> to resume:");
    for (const auto& session : *sessions) {
      std::string line = "  " + session.id;
      if (session.id == session_id_) {
        line += "  *current";
      }
      line += "  " + std::to_string(session.message_count) + " msg";
      if (session.metadata.is_object()) {
        if (const auto model = session.metadata.value("model", std::string{}); !model.empty()) {
          line += "  " + model;
        }
      }
      lines.push_back(std::move(line));
    }
    return lines;
  }

  std::string select_session(const std::string& id) override {
    auto store = client_.session_store();
    if (store == nullptr) {
      return "session store unavailable";
    }
    if (!id.empty() && !store->has_session(id)) {
      return "unknown session: " + id;
    }
    session_id_ = id;
    shown_ = 0;
    return {};
  }

  [[nodiscard]] std::vector<Setting> settings() override {
    std::vector<Setting> catalog = local_catalog();
    for (auto& setting : catalog) {
      setting.value = read_setting(client_.config(), setting);
    }
    return catalog;
  }

  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  std::string set_setting(const std::string& key, std::string value) override {
    const auto catalog = local_catalog();
    const auto found = std::find_if(catalog.begin(), catalog.end(),
                                    [&](const Setting& s) { return s.key == key; });
    if (found == catalog.end()) {
      return "unknown setting: " + key;
    }
    json parsed;
    std::string error;
    if (!parse_typed(found->kind, value, parsed, error)) {
      return error;
    }
    json overlay = json::object();
    set_nested(overlay, key, std::move(parsed));
    remember(key);
    // Selecting a provider auto-fills its canonical endpoint.
    if (key == "model.provider") {
      const std::string endpoint = default_endpoint(value);
      if (!endpoint.empty()) {
        set_nested(overlay, "model.base_url", endpoint);
        remember("model.base_url");
      }
    }
    client_.merge_config(overlay);
    rebuild();
    // A rebuild failure (e.g. no model chosen yet) is informational; the value
    // itself was accepted.
    return {};
  }

  std::string save_settings() override {
    std::vector<std::string> keys;
    for (const auto& key : changed_keys_) {
      if (key == "model.api_key") {
        continue;  // Never persist secrets to disk.
      }
      keys.push_back(key);
    }
    if (keys.empty()) {
      return {};
    }
    std::filesystem::path written;
    auto status = client_.persist_config(keys, &written);
    if (!status) {
      return status.error().message();
    }
    return {};
  }

  [[nodiscard]] std::vector<std::string> list_provider_models() override {
    if (http_ == nullptr) {
      return {};
    }
    const auto& config = client_.config();
    agent::ProviderSpec spec;
    spec.provider = string_config(config, "model.provider");
    if (spec.provider.empty()) {
      spec.provider = "openai";
    }
    spec.base_url = string_config(config, "model.base_url");
    spec.api_key = string_config(config, "model.api_key");
    auto models = agent::fetch_provider_models(*http_, spec);
    return models ? *models : std::vector<std::string>{};
  }

  std::vector<StyledLine> run(const std::string& prompt,
                              const std::function<void(const std::string&)>& on_delta,
                              core::CancellationToken cancellation) override {
    std::vector<StyledLine> lines;
    if (provider_ == nullptr) {
      lines.push_back("error: no model provider configured (open /config to set model.name)");
      return lines;
    }

    if (session_id_.empty()) {
      auto store = client_.session_store();
      if (store == nullptr) {
        lines.push_back("error: session store unavailable");
        return lines;
      }
      auto created = store->create_session({{"source", "tui"}});
      if (!created) {
        lines.push_back("error: " + created.error().message());
        return lines;
      }
      session_id_ = *created;
    }

    auto bus = client_.bus_ptr();
    auto subscription = bus->subscribe("model.delta", [&](const core::Event& event) {
      if (event.payload.contains("text") && event.payload.at("text").is_string()) {
        on_delta(event.payload.at("text").get<std::string>());
      }
    });

    // Capture the latest todo list written during the run (published by the
    // todo tools) so we can show it once the turn completes.
    json latest_todos;
    bool have_todos = false;
    auto todo_subscription = bus->subscribe("todo.updated", [&](const core::Event& event) {
      if (event.payload.contains("todos")) {
        latest_todos = event.payload.at("todos");
        have_todos = true;
      }
    });

    agent::AgentConfig config;
    config.model = model_;
    config.max_steps = 8;

    auto result = client_.continue_session(*provider_, session_id_, prompt, config, cancellation);
    if (!result) {
      lines.emplace_back("error: " + result.error().message(), LineStyle::Error);
      return lines;
    }
    const bool completed = result->state == agent::AgentState::Done;
    lines.emplace_back("· " + std::string(agent::to_string(result->state)) + "  (steps " +
                           std::to_string(result->steps) + ")",
                       completed ? LineStyle::Success : LineStyle::Dim);
    for (std::size_t i = shown_; i < result->transcript.size(); ++i) {
      append_message(lines, result->transcript[i]);
    }
    shown_ = result->transcript.size();

    if (have_todos) {
      lines.emplace_back("todos:", LineStyle::Dim);
      for (auto& todo_line : format_todo_lines(latest_todos)) {
        lines.emplace_back(std::move(todo_line));
      }
    }
    return lines;
  }

 private:
  /// Record a key changed this session (for persistence).
  void remember(const std::string& key) {
    if (std::find(changed_keys_.begin(), changed_keys_.end(), key) == changed_keys_.end()) {
      changed_keys_.push_back(key);
    }
  }

  /// Rebuild the model provider from the current configuration.
  void rebuild() {
    provider_.reset();
    model_.clear();
    provider_kind_.clear();
    last_error_.clear();
    if (http_ == nullptr) {
      last_error_ = "no HTTP transport available in this build";
      return;
    }
    auto spec = agent::provider_spec_from(client_.config());
    if (!spec) {
      last_error_ = spec.error().message();
      return;
    }
    auto built = agent::make_provider_with_fallbacks(*spec, agent::ModelRegistry::with_defaults(),
                                                     *http_, client_.bus_ptr(), max_fallbacks_);
    if (!built) {
      last_error_ = built.error().message();
      return;
    }
    provider_ = *built;
    model_ = spec->model;
    provider_kind_ = spec->provider;
  }

  sdk::Client& client_;
  agent::HttpClient* http_;
  std::size_t max_fallbacks_;
  std::shared_ptr<agent::ModelProvider> provider_;
  std::string model_;
  std::string provider_kind_;
  std::string last_error_;
  std::string session_id_;
  std::size_t shown_ = 0;
  std::vector<std::string> changed_keys_;
};

class RemoteBackend final : public Backend {
 public:
  explicit RemoteBackend(server::Client& client) : client_(client) {}

  [[nodiscard]] std::string describe() const override { return "remote | " + client_.base_url(); }

  [[nodiscard]] std::vector<std::string> list_tools() override {
    std::vector<std::string> lines;
    auto tools = client_.list_tools();
    if (!tools) {
      lines.push_back("error: " + tools.error().message());
      return lines;
    }
    for (const auto& tool : tools->value("tools", json::array())) {
      lines.push_back(tool.value("id", std::string{}) + "  " + tool.value("name", std::string{}));
    }
    return lines;
  }

  [[nodiscard]] std::vector<std::string> list_models() override {
    std::vector<std::string> lines;
    auto models = client_.list_models();
    if (!models) {
      lines.push_back("error: " + models.error().message());
      return lines;
    }
    for (const auto& model : models->value("models", json::array())) {
      lines.push_back(model.value("id", std::string{}) + "  [" +
                      model.value("provider", std::string{}) + "]");
    }
    return lines;
  }

  [[nodiscard]] std::vector<std::string> list_todos() override {
    return {"(todos are managed by the server)"};
  }

  [[nodiscard]] std::vector<std::string> list_pinned() override {
    return {"(pinned context is managed by the server)"};
  }

  [[nodiscard]] std::vector<std::string> list_sessions() override {
    auto sessions = client_.list_sessions();
    if (!sessions) {
      return {"error: " + sessions.error().message()};
    }
    const json arr = sessions->value("sessions", json::array());
    if (arr.empty()) {
      return {"(no sessions yet)"};
    }
    std::vector<std::string> lines;
    lines.push_back("sessions (newest first) — /sessions <id> to resume:");
    for (const auto& session : arr) {
      const std::string id = session.value("id", std::string{});
      std::string line = "  " + id;
      if (id == session_id_) {
        line += "  *current";
      }
      line += "  " + std::to_string(session.value("message_count", 0)) + " msg";
      const json meta = session.value("metadata", json::object());
      if (meta.is_object()) {
        if (const auto model = meta.value("model", std::string{}); !model.empty()) {
          line += "  " + model;
        }
      }
      lines.push_back(std::move(line));
    }
    return lines;
  }

  std::string select_session(const std::string& id) override {
    session_id_ = id;
    shown_ = 0;
    return {};
  }

  [[nodiscard]] std::vector<Setting> settings() override {
    auto config = client_.get_config();
    if (!config) {
      return {Setting{"",
                      "unavailable",
                      config.error().message(),
                      SettingKind::Text,
                      {},
                      "Server configuration could not be read."}};
    }
    return remote_catalog(*config);
  }

  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  std::string set_setting(const std::string& key, std::string value) override {
    (void)value;
    return "remote settings are read-only; change '" + key + "' on the server";
  }

  std::string save_settings() override {
    return "remote settings are read-only; edit configuration on the server";
  }

  [[nodiscard]] std::vector<std::string> list_provider_models() override {
    auto models = client_.list_models();
    if (!models) {
      return {};
    }
    std::vector<std::string> ids;
    for (const auto& entry : models->value("models", json::array())) {
      if (entry.contains("id") && entry.at("id").is_string()) {
        ids.push_back(entry.at("id").get<std::string>());
      }
    }
    return ids;
  }

  std::vector<StyledLine> run(const std::string& prompt,
                              const std::function<void(const std::string&)>& on_delta,
                              core::CancellationToken cancellation) override {
    core::CancellationSource stop;
    // Bridge caller cancellation to the event-stream teardown.
    [[maybe_unused]] auto cancel_bridge = cancellation.on_cancelled([&stop] { stop.cancel(); });
    std::thread delta_thread([&] {
      auto status = client_.subscribe_events(
          [&](const json& event) {
            if (event.value("topic", std::string{}) == "model.delta") {
              on_delta(event.value("payload", json::object()).value("text", std::string{}));
            }
            return true;
          },
          "*", stop.token());
      (void)status;  // best-effort: the stream ends when the run completes
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    if (session_id_.empty()) {
      auto created = client_.create_session({{"source", "tui"}});
      if (!created) {
        stop.cancel();
        delta_thread.join();
        return {"error: " + created.error().message()};
      }
      session_id_ = created->value("id", std::string{});
    }

    json request;
    request["prompt"] = prompt;
    request["session_id"] = session_id_;
    if (!model_.empty()) {
      request["model"] = model_;
    }
    auto result = client_.run_agent(request, cancellation);
    stop.cancel();
    delta_thread.join();

    std::vector<StyledLine> lines;
    if (!result) {
      lines.emplace_back("error: " + result.error().message(), LineStyle::Error);
      return lines;
    }
    const bool completed = result->value("state", std::string{}) == "completed";
    lines.emplace_back("· " + result->value("state", std::string{}) + "  (steps " +
                           std::to_string(result->value("steps", 0)) + ")",
                       completed ? LineStyle::Success : LineStyle::Dim);
    const json transcript = result->value("transcript", json::array());
    for (std::size_t i = shown_; i < transcript.size(); ++i) {
      const auto& message = transcript[i];
      std::string text;
      for (const auto& part : message.value("parts", json::array())) {
        if (part.value("kind", std::string{}) == "text") {
          text += part.value("text", std::string{});
        }
      }
      const std::string role = message.value("role", std::string{});
      LineStyle style = LineStyle::Plain;
      if (role == "user") {
        style = LineStyle::User;
      } else if (role == "assistant") {
        style = LineStyle::Assistant;
      }
      lines.emplace_back(role + ": " + text, style);
    }
    shown_ = transcript.size();
    return lines;
  }

 private:
  server::Client& client_;
  std::string model_;
  std::string session_id_;
  std::size_t shown_ = 0;
};

}  // namespace

std::unique_ptr<Backend> make_local_backend(sdk::Client& client, agent::HttpClient* http,
                                            std::size_t max_fallbacks) {
  return std::make_unique<LocalBackend>(client, http, max_fallbacks);
}

std::unique_ptr<Backend> make_remote_backend(server::Client& client) {
  return std::make_unique<RemoteBackend>(client);
}

}  // namespace freecoder::tui
