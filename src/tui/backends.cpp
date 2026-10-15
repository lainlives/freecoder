#include "freecoder/tui/backends.hpp"

#include <chrono>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "freecoder/agent/agent.hpp"
#include "freecoder/agent/message.hpp"
#include "freecoder/agent/registry.hpp"
#include "freecoder/core/event.hpp"
#include "freecoder/sdk/client.hpp"
#include "freecoder/server/client.hpp"

namespace freecoder::tui {
namespace {

using nlohmann::json;

/// Append a human-readable rendering of a message to `lines`.
void append_message(std::vector<std::string>& lines, const agent::Message& message) {
  std::string line = std::string(agent::to_string(message.role)) + ": ";
  const std::string text = message.text();
  if (!text.empty()) {
    line += text;
  }
  for (const auto& call : message.tool_calls()) {
    line += "[tool " + call.name + " " + call.arguments.dump() + "]";
  }
  for (const auto& part : message.parts) {
    if (part.kind == agent::Part::Kind::ToolResult) {
      line += "[result " + part.tool_name + " " + part.result.dump() +
              (part.is_error ? " ERROR" : "") + "]";
    }
  }
  lines.push_back(std::move(line));
}

class LocalBackend final : public Backend {
 public:
  LocalBackend(sdk::Client& client, agent::ModelProvider* provider, std::string model)
      : client_(client), provider_(provider), model_(std::move(model)) {}

  [[nodiscard]] std::string describe() const override {
    if (provider_ == nullptr) {
      return "local (no model provider configured)";
    }
    return "local (" + model_ + ")";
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

  std::vector<std::string> run(const std::string& prompt,
                               const std::function<void(const std::string&)>& on_delta) override {
    std::vector<std::string> lines;
    if (provider_ == nullptr) {
      lines.push_back("error: no model provider configured (set model.* or --provider)");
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

    agent::AgentConfig config;
    config.model = model_;
    config.max_steps = 8;

    auto result = client_.continue_session(*provider_, session_id_, prompt, config);
    if (!result) {
      lines.push_back("error: " + result.error().message());
      return lines;
    }
    lines.push_back("· " + std::string(agent::to_string(result->state)) + "  (steps " +
                    std::to_string(result->steps) + ")");
    for (std::size_t i = shown_; i < result->transcript.size(); ++i) {
      append_message(lines, result->transcript[i]);
    }
    shown_ = result->transcript.size();
    return lines;
  }

 private:
  sdk::Client& client_;
  agent::ModelProvider* provider_;
  std::string model_;
  std::string session_id_;
  std::size_t shown_ = 0;
};

class RemoteBackend final : public Backend {
 public:
  RemoteBackend(server::Client& client, std::string model)
      : client_(client), model_(std::move(model)) {}

  [[nodiscard]] std::string describe() const override {
    return "remote (" + client_.base_url() + ")";
  }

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

  std::vector<std::string> run(const std::string& prompt,
                               const std::function<void(const std::string&)>& on_delta) override {
    // Stream deltas from the server's event feed while the run is in flight.
    core::CancellationSource stop;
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
    auto result = client_.run_agent(request, stop.token());
    stop.cancel();
    delta_thread.join();

    std::vector<std::string> lines;
    if (!result) {
      lines.push_back("error: " + result.error().message());
      return lines;
    }
    lines.push_back("· " + result->value("state", std::string{}) + "  (steps " +
                    std::to_string(result->value("steps", 0)) + ")");
    const json transcript = result->value("transcript", json::array());
    for (std::size_t i = shown_; i < transcript.size(); ++i) {
      const auto& message = transcript[i];
      std::string text;
      for (const auto& part : message.value("parts", json::array())) {
        if (part.value("kind", std::string{}) == "text") {
          text += part.value("text", std::string{});
        }
      }
      lines.push_back(message.value("role", std::string{}) + ": " + text);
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

std::unique_ptr<Backend> make_local_backend(sdk::Client& client, agent::ModelProvider* provider,
                                            std::string model) {
  return std::make_unique<LocalBackend>(client, provider, std::move(model));
}

std::unique_ptr<Backend> make_remote_backend(server::Client& client) {
  return std::make_unique<RemoteBackend>(client, std::string{});
}

}  // namespace freecoder::tui