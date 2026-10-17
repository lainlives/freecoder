#include "freecoder/server/api.hpp"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "freecoder/agent/message.hpp"
#include "freecoder/agent/registry.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/core/log.hpp"
#include "freecoder/plugin/tool.hpp"
#include "freecoder/version.hpp"

namespace freecoder::server {
namespace {

using nlohmann::json;

[[nodiscard]] json tool_json(const plugin::ToolDescriptor& descriptor) {
  return json{{"id", descriptor.id},
              {"name", descriptor.name},
              {"description", descriptor.description},
              {"input_schema", descriptor.input_schema},
              {"capabilities", descriptor.capabilities}};
}

[[nodiscard]] json model_json(const agent::ModelInfo& info) {
  return json{{"id", info.id},
              {"provider", info.provider},
              {"display_name", info.display_name},
              {"context_window", info.context_window},
              {"max_output_tokens", info.max_output_tokens},
              {"supports_tools", info.supports_tools},
              {"supports_streaming", info.supports_streaming},
              {"supports_vision", info.supports_vision},
              {"prompt_price", info.prompt_price},
              {"completion_price", info.completion_price},
              {"aliases", info.aliases}};
}

[[nodiscard]] json error_json(const core::Error& error) {
  return json{{"error", error.message()}, {"code", std::string(core::to_string(error.code()))}};
}

[[nodiscard]] int status_for(core::ErrorCode code) {
  switch (code) {
    case core::ErrorCode::InvalidArgument:
      return 400;
    case core::ErrorCode::Unauthenticated:
    case core::ErrorCode::PermissionDenied:
      return 403;
    case core::ErrorCode::NotFound:
      return 404;
    case core::ErrorCode::AlreadyExists:
      return 409;
    case core::ErrorCode::FailedPrecondition:
      return 412;
    case core::ErrorCode::Timeout:
      return 504;
    case core::ErrorCode::Unavailable:
      return 503;
    case core::ErrorCode::Cancelled:
      return 499;
    case core::ErrorCode::ResourceExhausted:
      return 429;
    default:
      return 500;
  }
}

/// Convert a `Result<json>` into a `Response`, mapping errors to status codes.
[[maybe_unused]] [[nodiscard]] Response from_result(const core::Result<json>& result) {
  if (!result) {
    return Response::json(status_for(result.error().code()), error_json(result.error()));
  }
  return Response::json(200, *result);
}

}  // namespace

Router make_router(ApiContext context) {
  Router router;
  sdk::Client* client = context.client;
  agent::ModelProvider* provider = context.provider;
  agent::ModelCatalogue* catalogue = context.catalogue;
  const core::CancellationToken shutdown = context.shutdown;

  router.get("/health", [client](const Request&) {
    return Response::json(200, json{{"status", "ok"},
                                    {"version", freecoder::kVersion},
                                    {"tools", client->tools().size()},
                                    {"plugins", client->plugins().size()}});
  });

  router.get("/v1/tools", [client](const Request&) {
    json tools = json::array();
    for (const auto& descriptor : client->tools().list()) {
      tools.push_back(tool_json(descriptor));
    }
    return Response::json(200, json{{"tools", std::move(tools)}});
  });

  router.get("/v1/models", [catalogue](const Request&) {
    const std::vector<agent::ModelInfo> available =
        catalogue != nullptr ? catalogue->list() : agent::ModelRegistry::with_defaults().list();
    json models = json::array();
    for (const auto& info : available) {
      models.push_back(model_json(info));
    }
    return Response::json(200, json{{"models", std::move(models)}});
  });

  router.get("/v1/config", [client](const Request&) {
    const auto& config = client->config();
    json out = json::object();
    const auto copy = [&](const char* out_key, const char* path) {
      if (auto node = config.find(path)) {
        out[out_key] = *node;
      }
    };
    // Provider/model and sampling settings only; never the API key.
    copy("provider", "model.provider");
    copy("model", "model.name");
    copy("base_url", "model.base_url");
    copy("temperature", "model.temperature");
    copy("top_p", "model.top_p");
    copy("max_tokens", "model.max_tokens");
    copy("stream", "model.stream");
    copy("timeout_ms", "model.timeout_ms");
    copy("log_level", "log.level");
    return Response::json(200, out);
  });

  router.post("/v1/registry/resolve", [catalogue](const Request& request) {
    auto body = request.json();
    if (!body) {
      return Response::error(400, body.error().message());
    }
    const std::string id = body->value("model", std::string{});
    if (id.empty()) {
      return Response::error(400, "field 'model' is required");
    }
    agent::ModelRegistry registry;
    if (catalogue != nullptr) {
      for (auto& info : catalogue->list()) {
        registry.add(std::move(info));
      }
    } else {
      registry = agent::ModelRegistry::with_defaults();
    }
    auto info = registry.find(id);
    if (!info) {
      return Response::error(404, "unknown model: " + id);
    }
    json chain = json::array();
    for (const auto& candidate : registry.fallback_chain(id, 3)) {
      chain.push_back(candidate.id);
    }
    return Response::json(200, json{{"model", model_json(*info)}, {"fallbacks", chain}});
  });

  router.post("/v1/tools/:id/invoke", [client](const Request& request) {
    auto body = request.json();
    if (!body) {
      return Response::error(400, body.error().message());
    }
    const json input = body->value("input", json::object());
    auto result = client->call_tool(request.params.at("id"), input);
    if (!result) {
      return Response::json(status_for(result.error().code()), error_json(result.error()));
    }
    return Response::json(200, json{{"output", result->output}, {"truncated", result->truncated}});
  });

  router.get("/v1/sessions", [client](const Request&) {
    if (auto status = client->ensure_session_store(); !status) {
      return Response::json(status_for(status.error().code()), error_json(status.error()));
    }
    auto sessions = client->session_store()->list_sessions();
    if (!sessions) {
      return Response::json(status_for(sessions.error().code()), error_json(sessions.error()));
    }
    json out = json::array();
    for (const auto& session : *sessions) {
      out.push_back(json{{"id", session.id},
                         {"metadata", session.metadata},
                         {"created_at_ms", session.created_at_ms},
                         {"updated_at_ms", session.updated_at_ms},
                         {"message_count", session.message_count}});
    }
    return Response::json(200, json{{"sessions", std::move(out)}});
  });

  router.post("/v1/sessions", [client](const Request& request) {
    if (auto status = client->ensure_session_store(); !status) {
      return Response::json(status_for(status.error().code()), error_json(status.error()));
    }
    auto body = request.json();
    if (!body) {
      return Response::error(400, body.error().message());
    }
    auto id = client->session_store()->create_session(body->value("metadata", json::object()));
    if (!id) {
      return Response::json(status_for(id.error().code()), error_json(id.error()));
    }
    return Response::json(201, json{{"id", *id}});
  });

  router.get("/v1/sessions/:id/messages", [client](const Request& request) {
    const std::string id = request.params.at("id");
    auto store = client->session_store();
    if (store == nullptr || !store->has_session(id)) {
      return Response::error(404, "unknown session: " + id);
    }
    auto messages = store->messages(id);
    if (!messages) {
      return Response::json(status_for(messages.error().code()), error_json(messages.error()));
    }
    json out = json::array();
    for (const auto& message : *messages) {
      out.push_back(message);
    }
    return Response::json(200, json{{"messages", std::move(out)}});
  });

  router.get("/v1/sessions/:id/events", [client](const Request& request) {
    const std::string id = request.params.at("id");
    auto store = client->session_store();
    if (store == nullptr || !store->has_session(id)) {
      return Response::error(404, "unknown session: " + id);
    }
    auto events = store->events(id);
    if (!events) {
      return Response::json(status_for(events.error().code()), error_json(events.error()));
    }
    json out = json::array();
    for (const auto& event : *events) {
      out.push_back(
          json{{"topic", event.topic}, {"payload", event.payload}, {"sequence", event.sequence}});
    }
    return Response::json(200, json{{"events", std::move(out)}});
  });

  // Live event stream (server-sent events).
  router.get("/v1/events", [client, shutdown](const Request& request) {
    std::string topic = "*";
    if (auto params = request.query_params(); params.contains("topic")) {
      topic = params["topic"];
    }
    auto bus = client->bus_ptr();

    Response response;
    response.status = 200;
    response.headers.push_back({"Content-Type", "text/event-stream"});
    response.headers.push_back({"Cache-Control", "no-cache"});
    response.stream = [bus, topic, shutdown](Stream& out) {
      std::mutex mutex;
      std::condition_variable cv;
      std::deque<std::string> queue;
      bool closed = false;

      auto subscription = bus->subscribe(topic, [&](const core::Event& event) {
        {
          std::lock_guard lock(mutex);
          queue.push_back(
              "data: " +
              json{{"topic", event.topic}, {"payload", event.payload}, {"sequence", event.sequence}}
                  .dump() +
              "\n\n");
        }
        cv.notify_all();
      });

      if (!out.write(": connected\n\n")) {
        return;
      }
      while (!shutdown.is_cancelled()) {
        std::string item;
        {
          std::unique_lock lock(mutex);
          cv.wait_for(lock, std::chrono::seconds(10), [&] { return !queue.empty() || closed; });
          if (queue.empty()) {
            item = ": ping\n\n";
          } else {
            item = std::move(queue.front());
            queue.pop_front();
          }
        }
        if (!out.write(item)) {
          break;
        }
      }
      (void)subscription;
    };
    return response;
  });

  router.post("/v1/agent/run", [client, provider](const Request& request) {
    if (provider == nullptr) {
      return Response::error(503, "no model provider is configured on the server");
    }
    auto body = request.json();
    if (!body) {
      return Response::error(400, body.error().message());
    }
    const std::string prompt = body->value("prompt", std::string{});
    if (prompt.empty()) {
      return Response::error(400, "field 'prompt' is required");
    }

    agent::AgentConfig config;
    config.model = body->value("model", std::string{});
    config.max_steps = body->value("max_steps", 8);
    const std::string session_id = body->value("session_id", std::string{});

    core::Result<agent::AgentRun> run = [&]() -> core::Result<agent::AgentRun> {
      if (!session_id.empty()) {
        // Continue an existing conversation, carrying prior context.
        return client->continue_session(*provider, session_id, prompt, config);
      }
      std::vector<agent::Message> initial;
      if (const std::string system = body->value("system", std::string{}); !system.empty()) {
        initial.push_back(agent::Message::text_message(agent::Role::System, system));
      }
      initial.push_back(agent::Message::text_message(agent::Role::User, prompt));
      return client->run_agent(*provider, std::move(initial), config);
    }();
    if (!run) {
      return Response::json(status_for(run.error().code()), error_json(run.error()));
    }
    json transcript = json::array();
    for (const auto& message : run->transcript) {
      transcript.push_back(message);
    }
    const int status = run->ok() ? 200
                                 : status_for(run->state == agent::AgentState::Cancelled
                                                  ? core::ErrorCode::Cancelled
                                                  : core::ErrorCode::Internal);
    return Response::json(status, json{{"state", std::string(agent::to_string(run->state))},
                                       {"steps", run->steps},
                                       {"session_id", run->session_id},
                                       {"error", run->error},
                                       {"transcript", std::move(transcript)}});
  });

  return router;
}

}  // namespace freecoder::server