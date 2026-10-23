#include <atomic>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "freecoder/agent/llama_cpp.hpp"
#include "freecoder/agent/model_catalog.hpp"
#include "freecoder/agent/openai_compat.hpp"
#include "freecoder/agent/provider.hpp"
#include "freecoder/agent/registry.hpp"
#include "freecoder/agent/transport.hpp"
#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/log.hpp"
#include "freecoder/github/tools.hpp"
#include "freecoder/plugin/builtin_tools.hpp"
#include "freecoder/plugin/tool.hpp"
#include "freecoder/sdk/builtin_task.hpp"
#include "freecoder/sdk/builtin_web.hpp"
#include "freecoder/sdk/client.hpp"
#include "freecoder/server/api.hpp"
#include "freecoder/server/client.hpp"
#include "freecoder/server/http.hpp"
#include "freecoder/tui/app.hpp"
#include "freecoder/tui/backends.hpp"
#include "freecoder/version.hpp"

namespace {

using nlohmann::json;

/// Provider selection collected from CLI flags and the environment.
struct ProviderOptions {
  std::string provider;
  std::string endpoint;
  std::string api_key;
  std::string model;
  bool no_fallback = false;

  [[nodiscard]] bool configured() const noexcept { return !provider.empty() || !endpoint.empty(); }
};

void print_usage(std::ostream& out) {
  out << "freecoder " << freecoder::kVersion << " — a C++ agent runtime and plugin platform\n\n"
      << "Usage: freecoder [command] [options]\n\n"
      << "Commands:\n"
      << "  info                 Show version, config sources and tool count\n"
      << "  tools                List registered tools\n"
      << "  models [--live]      List models (--live pulls the OpenRouter catalogue)\n"
      << "  sessions             List recorded sessions (newest first)\n"
      << "  call <id> [json]     Invoke a tool with a JSON input object\n"
      << "  agent <prompt>       Run the agent loop (mock model by default)\n"
      << "  events [topic]       Stream live events (server mode)\n"
      << "  serve                Start an HTTP server for clients to connect to\n"
      << "  tui                  Interactive terminal UI (local or --server)\n"
      << "  run [--plugin DIR]   Start the engine (loads plugins) and idle\n\n"
      << "Options:\n"
      << "  -h, --help           Show this help\n"
      << "  -v, --version        Show version\n"
      << "  --server URL         Connect to a running freecoder server\n"
      << "  --token TOKEN        Bearer token for server auth (or FREECODER_SERVER_TOKEN)\n"
      << "  --host HOST          Server bind address (serve), default 127.0.0.1\n"
      << "  --port PORT          Server bind port (serve), default 8787\n"
      << "  --provider NAME      Provider: openrouter|anthropic|llama|llamacpp|openai\n"
      << "  --endpoint URL       Base URL for an OpenAI-compatible endpoint\n"
      << "  --api-key KEY        API key (or OPENROUTER_API_KEY / ANTHROPIC_API_KEY)\n"
      << "  --model NAME         Model name (or GGUF path for --provider llamacpp)\n"
      << "  --no-fallback        Disable automatic model fallbacks\n"
      << "  --live               Fetch the live OpenRouter model list (models command)\n"
      << "  --session ID         Continue an existing session (multi-turn)\n"
      << "  --session-db PATH    Override the session database (default: "
         "~/.freecoder/sessions.db)\n";
}

/// A tiny built-in tool so the CLI is useful before any plugin is loaded.
void register_builtin_tools(freecoder::sdk::Client& client) {
  freecoder::plugin::ToolRegistry& registry = client.tools();
  freecoder::plugin::ToolDescriptor echo;
  echo.id = "core.echo";
  echo.name = "Echo";
  echo.description = "Returns the provided input unchanged.";
  echo.input_schema = {{"type", "object"}};
  echo.capabilities = {"pure"};

  if (const auto status = registry.add(freecoder::plugin::make_tool(
          std::move(echo),
          [](const json& input, freecoder::plugin::ToolContext&)
              -> freecoder::core::Result<freecoder::plugin::ToolResult> {
            return freecoder::plugin::ToolResult{.output = input};
          }));
      !status) {
    freecoder::core::Log::logger()->warn("core.echo unavailable: {}", status.error().message());
  }

  // Core file tools (read/write/edit/list); edits report a unified diff.
  for (const auto& status : {freecoder::plugin::register_file_tools(registry),
                             freecoder::plugin::register_search_tools(registry),
                             freecoder::plugin::register_shell_tools(registry),
                             freecoder::plugin::register_todo_tools(registry),
                             freecoder::sdk::register_task_tools(registry),
                             freecoder::plugin::register_pin_tools(registry)}) {
    if (!status) {
      freecoder::core::Log::logger()->warn("built-in tools unavailable: {}",
                                           status.error().message());
    }
  }

#if defined(FREECODER_HAVE_CURL)
  // Process-lifetime HTTP client backing the web tools.
  static freecoder::agent::CurlHttpClient tool_http;
  if (const auto status = freecoder::sdk::register_web_tools(registry, tool_http); !status) {
    freecoder::core::Log::logger()->warn("web tools unavailable: {}", status.error().message());
  }

  // GitHub integration (device-flow auth + REST tools). No-op unless
  // `github.enabled` is set in the configuration.
  if (const auto status =
          freecoder::github::register_github_tools(registry, client.config(), tool_http);
      !status) {
    freecoder::core::Log::logger()->warn("github tools unavailable: {}", status.error().message());
  }
#endif
}

int command_tools(freecoder::sdk::Client& client) {
  const auto tools = client.tools().list();
  if (tools.empty()) {
    std::cout << "No tools registered.\n";
    return EXIT_SUCCESS;
  }
  for (const auto& tool : tools) {
    std::cout << tool.id << "  (" << tool.name << ")\n";
    if (!tool.description.empty()) {
      std::cout << "    " << tool.description << "\n";
    }
  }
  std::cout << "\n" << tools.size() << " tool(s).\n";
  return EXIT_SUCCESS;
}

int command_sessions(freecoder::sdk::Client& client) {
  if (auto status = client.ensure_session_store(); !status) {
    std::cerr << "error: " << status.error().message() << "\n";
    return EXIT_FAILURE;
  }
  auto store = client.session_store();
  if (store == nullptr) {
    std::cerr << "error: session store unavailable\n";
    return EXIT_FAILURE;
  }
  auto sessions = store->list_sessions();
  if (!sessions) {
    std::cerr << "error: " << sessions.error().message() << "\n";
    return EXIT_FAILURE;
  }
  if (sessions->empty()) {
    std::cout << "No sessions recorded.\n";
    return EXIT_SUCCESS;
  }
  for (const auto& session : *sessions) {
    std::cout << session.id << "  " << session.message_count << " msg";
    if (session.metadata.is_object()) {
      if (const auto model = session.metadata.value("model", std::string{}); !model.empty()) {
        std::cout << "  " << model;
      }
    }
    std::cout << "\n";
  }
  std::cout << "\n" << sessions->size() << " session(s).\n";
  return EXIT_SUCCESS;
}

int command_info(freecoder::sdk::Client& client) {
  std::cout << "freecoder " << freecoder::kVersion << "\n"
            << "tools:       " << client.tools().size() << "\n"
            << "plugins:     " << client.plugins().size() << "\n"
            << "config keys: " << client.config().document().size() << "\n";
  const auto& sources = client.config().sources();
  if (sources.empty()) {
    std::cout << "config src:  (defaults + environment)\n";
  } else {
    for (const auto& source : sources) {
      std::cout << "config src:  " << source.string() << "\n";
    }
  }
  return EXIT_SUCCESS;
}

int command_models(bool live) {
  using namespace freecoder::agent;
  ModelRegistry registry = ModelRegistry::with_defaults();

  if (live) {
#if defined(FREECODER_HAVE_CURL)
    if (curl_available()) {
      CurlHttpClient http;
      auto fetched = fetch_openrouter_models(http, openrouter_api_key_from_env());
      if (fetched) {
        registry = ModelRegistry{};
        for (auto& model : *fetched) {
          registry.add(std::move(model));
        }
      } else {
        std::cerr << "warning: live model list unavailable (" << fetched.error().message()
                  << "); showing the built-in registry\n";
      }
    } else {
      std::cerr << "warning: libcurl is not available; showing the built-in registry\n";
    }
#else
    std::cerr << "warning: this build has no libcurl support; showing the built-in registry\n";
#endif
  }

  for (const auto& model : registry.list()) {
    std::cout << model.id << "  [" << model.provider << "]";
    if (!model.display_name.empty() && model.display_name != model.id) {
      std::cout << "  " << model.display_name;
    }
    if (model.context_window > 0) {
      std::cout << "  ctx=" << model.context_window;
    }
    if (model.max_output_tokens > 0) {
      std::cout << "  max_out=" << model.max_output_tokens;
    }
    if (model.supports_tools) {
      std::cout << "  tools";
    }
    if (model.supports_vision) {
      std::cout << "  vision";
    }
    if (model.prompt_price > 0.0 || model.completion_price > 0.0) {
      std::cout << "  $" << model.prompt_price << "/$" << model.completion_price << " per Mtok";
    }
    std::cout << "\n";
  }
  std::cout << "\n" << registry.size() << " model(s).\n";
  return EXIT_SUCCESS;
}

int command_call(freecoder::sdk::Client& client, const std::vector<std::string>& args) {
  if (args.empty()) {
    std::cerr << "error: `call` requires a tool id\n";
    return EXIT_FAILURE;
  }
  const std::string& id = args.front();
  json input = json::object();
  if (args.size() > 1) {
    try {
      input = json::parse(args[1]);
    } catch (const json::parse_error& e) {
      std::cerr << "error: invalid JSON input: " << e.what() << "\n";
      return EXIT_FAILURE;
    }
  }
  auto result = client.call_tool(id, input);
  if (!result) {
    std::cerr << "error: " << result.error().message() << "\n";
    return EXIT_FAILURE;
  }
  std::cout << result->output.dump(2) << "\n";
  return EXIT_SUCCESS;
}

int command_run(freecoder::sdk::Client& client) {
  const auto status = client.start();
  if (!status) {
    std::cerr << "error: " << status.error().message() << "\n";
    return EXIT_FAILURE;
  }
  std::cout << "freecoder engine started with " << client.plugins().size() << " plugin(s) and "
            << client.tools().size() << " tool(s).\n";
  std::cout << "running: " << (client.running() ? "yes" : "no") << "\n";
  if (const auto stopped = client.stop(); !stopped) {
    std::cerr << "warning: shutdown reported: " << stopped.error().message() << "\n";
  }
  return EXIT_SUCCESS;
}

/// A deterministic model for the CLI demo: it calls a tool on the first turn,
/// then reports completion. No API key or network required.
class MockModel final : public freecoder::agent::ModelProvider {
 public:
  [[nodiscard]] std::string_view id() const noexcept override { return "mock"; }

  [[nodiscard]] freecoder::core::Result<freecoder::agent::GenerateResponse> generate(
      const freecoder::agent::GenerateRequest& request,
      freecoder::core::CancellationToken) override {
    using namespace freecoder::agent;

    bool has_tool_result = false;
    std::string last_user_text;
    for (const auto& message : request.messages) {
      if (message.role == Role::User) {
        last_user_text = message.text();
      }
      if (message.role == Role::Tool) {
        has_tool_result = true;
      }
    }

    GenerateResponse response;
    if (!has_tool_result && !request.tools.empty()) {
      const std::string& tool_id = request.tools.front().id;
      response.message = Message::assistant(
          {Part::make_tool_call("call_1", tool_id, {{"text", last_user_text}})}, "mock");
      response.finish_reason = FinishReason::ToolCalls;
      return response;
    }

    const std::string summary =
        has_tool_result ? "Completed the requested tool call." : "No tools were available.";
    response.message = Message::assistant({Part::make_text(summary)}, "mock");
    response.finish_reason = FinishReason::Stop;
    return response;
  }
};

int command_agent(freecoder::sdk::Client& client, const std::vector<std::string>& args,
                  const ProviderOptions& options, const std::string& session_id) {
  using namespace freecoder::agent;

  const std::string prompt = args.empty() ? "hello from freecoder" : args.front();

  // Resolve which provider to use: explicit flags/env first, then the layered
  // application config; otherwise fall back to the built-in mock model.
  std::unique_ptr<HttpClient> http;
  std::shared_ptr<ModelProvider> model;
  {
    ProviderSpec spec;
    bool use_remote = false;

    if (options.configured()) {
      spec.provider = options.provider.empty() ? "openai" : options.provider;
      spec.model = options.model;
      spec.base_url = options.endpoint;
      spec.api_key = options.api_key;
      use_remote = true;
    } else if (auto from_config = provider_spec_from(client.config()); from_config) {
      spec = *from_config;
      use_remote = true;
    }

    if (use_remote && (spec.provider == "llamacpp" || spec.provider == "llama.cpp")) {
      LlamaCppConfig llama;
      llama.model_path = spec.model;  // `--model` is the GGUF path for in-process.
      model = std::make_shared<LlamaCppProvider>(std::move(llama));
      std::cerr << "using provider 'llama.cpp' (in-process)\n";
    } else if (use_remote) {
      if (spec.model.empty()) {
        std::cerr << "error: a model name is required (pass --model)\n";
        return EXIT_FAILURE;
      }
#if defined(FREECODER_HAVE_CURL)
      http = std::make_unique<CurlHttpClient>();
      const ModelRegistry registry = ModelRegistry::with_defaults();
      auto built = make_provider_with_fallbacks(spec, registry, *http, client.bus_ptr(),
                                                options.no_fallback ? 0 : 2);
      if (!built) {
        std::cerr << "error: " << built.error().message() << "\n";
        return EXIT_FAILURE;
      }
      model = std::move(*built);
      std::cerr << "using provider '" << model->id() << "' (model '" << spec.model << "')\n";
#else
      std::cerr << "error: this build was compiled without libcurl support\n";
      return EXIT_FAILURE;
#endif
    } else {
      model = std::make_shared<MockModel>();
    }
  }

  AgentConfig config;
  config.model = std::string(model->id());
  config.max_steps = 8;

  freecoder::core::Result<AgentRun> run =
      session_id.empty()
          ? client.run_agent(*model, {Message::text_message(Role::User, prompt)}, config)
          : client.continue_session(*model, session_id, prompt, config);
  if (!run) {
    std::cerr << "error: " << run.error().message() << "\n";
    return EXIT_FAILURE;
  }

  std::cout << "state:   " << to_string(run->state) << "\n"
            << "steps:   " << run->steps << "\n"
            << "session: " << run->session_id << "\n\n";

  for (const auto& message : run->transcript) {
    std::cout << "- " << to_string(message.role) << ": ";
    if (!message.text().empty()) {
      std::cout << message.text();
    }
    for (const auto& call : message.tool_calls()) {
      std::cout << "[tool_call " << call.name << " " << call.arguments.dump() << "]";
    }
    for (const auto& part : message.parts) {
      if (part.kind == Part::Kind::ToolResult) {
        std::cout << "[tool_result " << part.tool_name << " " << part.result.dump()
                  << (part.is_error ? " ERROR" : "") << "]";
      }
    }
    std::cout << "\n";
  }
  if (!run->error.empty()) {
    std::cout << "\nerror: " << run->error << "\n";
  }
  return run->ok() ? EXIT_SUCCESS : EXIT_FAILURE;
}

// --- Remote (client/server) commands -----------------------------------------

int remote_info(freecoder::server::Client& client) {
  auto health = client.health();
  if (!health) {
    std::cerr << "error: " << health.error().message() << "\n";
    return EXIT_FAILURE;
  }
  std::cout << "server:  " << client.base_url() << "\n"
            << "version: " << health->value("version", "") << "\n"
            << "tools:   " << health->value("tools", 0) << "\n"
            << "plugins: " << health->value("plugins", 0) << "\n";
  return EXIT_SUCCESS;
}

int remote_tools(freecoder::server::Client& client) {
  auto tools = client.list_tools();
  if (!tools) {
    std::cerr << "error: " << tools.error().message() << "\n";
    return EXIT_FAILURE;
  }
  for (const auto& tool : tools->at("tools")) {
    std::cout << tool.value("id", "") << "  (" << tool.value("name", "") << ")\n";
    const std::string description = tool.value("description", "");
    if (!description.empty()) {
      std::cout << "    " << description << "\n";
    }
  }
  std::cout << "\n" << tools->at("tools").size() << " tool(s).\n";
  return EXIT_SUCCESS;
}

int remote_models(freecoder::server::Client& client) {
  auto models = client.list_models();
  if (!models) {
    std::cerr << "error: " << models.error().message() << "\n";
    return EXIT_FAILURE;
  }
  for (const auto& model : models->at("models")) {
    std::cout << model.value("id", "") << "  [" << model.value("provider", "") << "]\n";
  }
  std::cout << "\n" << models->at("models").size() << " model(s).\n";
  return EXIT_SUCCESS;
}

int remote_call(freecoder::server::Client& client, const std::vector<std::string>& args) {
  if (args.empty()) {
    std::cerr << "error: `call` requires a tool id\n";
    return EXIT_FAILURE;
  }
  json input = json::object();
  if (args.size() > 1) {
    try {
      input = json::parse(args[1]);
    } catch (const json::parse_error& e) {
      std::cerr << "error: invalid JSON input: " << e.what() << "\n";
      return EXIT_FAILURE;
    }
  }
  auto result = client.invoke_tool(args[0], input);
  if (!result) {
    std::cerr << "error: " << result.error().message() << "\n";
    return EXIT_FAILURE;
  }
  std::cout << result->at("output").dump(2) << "\n";
  return EXIT_SUCCESS;
}

int remote_agent(freecoder::server::Client& client, const std::vector<std::string>& args,
                 const ProviderOptions& options, const std::string& session_id) {
  json request;
  request["prompt"] = args.empty() ? "hello from freecoder" : args.front();
  if (!options.model.empty()) {
    request["model"] = options.model;
  }
  if (!session_id.empty()) {
    request["session_id"] = session_id;
  }
  auto run = client.run_agent(request);
  if (!run) {
    std::cerr << "error: " << run.error().message() << "\n";
    return EXIT_FAILURE;
  }
  std::cout << "state:   " << run->value("state", "") << "\n"
            << "steps:   " << run->value("steps", 0) << "\n"
            << "session: " << run->value("session_id", "") << "\n\n";
  for (const auto& message : run->at("transcript")) {
    std::cout << "- " << message.value("role", "") << ": ";
    for (const auto& part : message.at("parts")) {
      const std::string kind = part.value("kind", "");
      if (kind == "text") {
        std::cout << part.value("text", "");
      } else if (kind == "tool_call") {
        std::cout << "[tool_call " << part.value("name", "") << " "
                  << part.value("arguments", json::object()).dump() << "]";
      } else if (kind == "tool_result") {
        std::cout << "[tool_result " << part.value("name", "") << " "
                  << part.value("result", json::object()).dump() << "]";
      }
    }
    std::cout << "\n";
  }
  const std::string error = run->value("error", "");
  if (!error.empty()) {
    std::cout << "\nerror: " << error << "\n";
  }
  return run->value("state", "") == "done" ? EXIT_SUCCESS : EXIT_FAILURE;
}

int remote_events(freecoder::server::Client& client, const std::vector<std::string>& args) {
  const std::string topic = args.empty() ? "*" : args.front();
  std::cout << "streaming events (topic " << topic << "); Ctrl-C to stop\n";
  auto status = client.subscribe_events(
      [&](const json& event) {
        std::cout << event.value("topic", "") << " "
                  << event.value("payload", json::object()).dump() << std::endl;
        return true;
      },
      topic);
  if (!status) {
    std::cerr << "error: " << status.error().message() << "\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}

std::atomic<bool> g_interrupted{false};

void on_signal(int /*signal*/) {
  g_interrupted.store(true);
}

int command_serve(const std::string& host, std::uint16_t port, const ProviderOptions& options,
                  std::string auth_token) {
  using namespace freecoder;

  sdk::ClientOptions client_options;
  client_options.log_level = core::Log::Level::Warn;
  if (const char* dir = std::getenv("FREECODER_PLUGIN_DIR"); dir != nullptr) {
    client_options.plugin_dir = dir;
  }
  auto created = sdk::Client::create(client_options);
  if (!created) {
    std::cerr << "error: " << created.error().message() << "\n";
    return EXIT_FAILURE;
  }
  auto client = std::move(*created);
  register_builtin_tools(*client);
  if (auto started = client->start(); !started) {
    std::cerr << "error: " << started.error().message() << "\n";
    return EXIT_FAILURE;
  }

  std::unique_ptr<agent::HttpClient> http;
  std::shared_ptr<agent::ModelProvider> provider;
#if defined(FREECODER_HAVE_CURL)
  agent::ProviderSpec spec;
  bool have_provider = false;
  if (options.configured()) {
    spec.provider = options.provider.empty() ? "openai" : options.provider;
    spec.model = options.model;
    spec.base_url = options.endpoint;
    spec.api_key = options.api_key;
    have_provider = true;
  } else if (auto from_config = agent::provider_spec_from(client->config()); from_config) {
    spec = *from_config;
    have_provider = true;
  }
  if (have_provider && !spec.model.empty()) {
    http = std::make_unique<agent::CurlHttpClient>();
    auto built = agent::make_provider_with_fallbacks(spec, agent::ModelRegistry::with_defaults(),
                                                     *http, client->bus_ptr(), 2);
    if (built) {
      provider = std::move(*built);
    } else {
      std::cerr << "warning: model provider unavailable: " << built.error().message() << "\n";
    }
  }
#endif

  auto shutdown = std::make_shared<core::CancellationSource>();

  // Live model catalogue for /v1/models. Enabled by default but configurable
  // via server.live_models; when disabled (or without libcurl) the endpoint
  // falls back to the built-in registry.
  agent::ModelCatalogue catalogue;
  bool live_models = true;
  if (auto configured = client->config().find("server.live_models");
      configured && configured->is_boolean()) {
    live_models = configured->get<bool>();
  }
  bool catalogue_online = false;
#if defined(FREECODER_HAVE_CURL)
  std::unique_ptr<agent::CurlHttpClient> catalogue_http;
  if (live_models) {
    catalogue_http = std::make_unique<agent::CurlHttpClient>();
    catalogue.configure(catalogue_http.get(), std::chrono::minutes(5),
                        std::chrono::milliseconds{5000}, agent::openrouter_api_key_from_env());
    catalogue_online = true;
  }
#else
  (void)live_models;
#endif

  server::ApiContext context{client.get(), provider.get(), &catalogue, shutdown->token()};

  // Auth token: flag/env first, then server.token from config.
  if (auth_token.empty()) {
    if (auto from_config = client->config().find("server.token");
        from_config && from_config->is_string()) {
      auth_token = from_config->get<std::string>();
    }
  }

  server::ServerOptions server_options;
  server_options.host = host;
  server_options.port = port;
  server_options.auth_token = auth_token;
  server_options.cancellation = shutdown;
  server::HttpServer server(server_options, server::make_router(context));

  auto started = server.start();
  if (!started) {
    std::cerr << "error: " << started.error().message() << "\n";
    return EXIT_FAILURE;
  }

  std::cout << "freecoder server listening on " << server.url() << "\n";
  std::cout << "model provider: " << (provider ? "enabled" : "none")
            << "  (set model.* in config or use --provider)\n";
  std::cout << "model catalogue: " << (catalogue_online ? "live (openrouter)" : "built-in") << "\n";
  if (auth_token.empty()) {
    std::cout << "auth: disabled (set server.token, --token, or FREECODER_SERVER_TOKEN)\n";
  } else {
    std::cout << "auth: bearer token required\n";
  }
  std::cout << "press Ctrl-C to stop\n";

  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);
  while (!g_interrupted.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  server.stop();
  return EXIT_SUCCESS;
}

#if defined(FREECODER_HAVE_CURL)
int command_tui_remote(const std::string& url, const std::string& token) {
  freecoder::agent::CurlHttpClient http;
  freecoder::server::Client client(url, http);
  client.set_token(token);
  auto backend = freecoder::tui::make_remote_backend(client);
  freecoder::tui::TuiApp app(std::move(backend), "freecoder");
  return app.run();
}
#endif

int command_tui(const std::string& server_url, const std::string& server_token,
                const ProviderOptions& options) {
  using namespace freecoder;

  if (!server_url.empty()) {
#if defined(FREECODER_HAVE_CURL)
    return command_tui_remote(server_url, server_token);
#else
    std::cerr << "error: this build was compiled without libcurl support\n";
    return EXIT_FAILURE;
#endif
  }

  sdk::ClientOptions client_options;
  client_options.log_level = core::Log::Level::Warn;
  if (const char* dir = std::getenv("FREECODER_PLUGIN_DIR"); dir != nullptr) {
    client_options.plugin_dir = dir;
  }
  auto created = sdk::Client::create(client_options);
  if (!created) {
    std::cerr << "error: " << created.error().message() << "\n";
    return EXIT_FAILURE;
  }
  auto client = std::move(*created);
  register_builtin_tools(*client);
  if (auto started = client->start(); !started) {
    std::cerr << "error: " << started.error().message() << "\n";
    return EXIT_FAILURE;
  }

  // Seed the live config with any CLI provider flags so the options menu (and
  // the provider the backend builds) reflect them.
  if (options.configured() || !options.api_key.empty() || !options.model.empty()) {
    nlohmann::json overlay = {{"model", nlohmann::json::object()}};
    if (!options.provider.empty()) {
      overlay["model"]["provider"] = options.provider;
    }
    if (!options.model.empty()) {
      overlay["model"]["name"] = options.model;
    }
    if (!options.endpoint.empty()) {
      overlay["model"]["base_url"] = options.endpoint;
    }
    if (!options.api_key.empty()) {
      overlay["model"]["api_key"] = options.api_key;
    }
    client->merge_config(overlay);
  }

  std::unique_ptr<agent::HttpClient> http;
#if defined(FREECODER_HAVE_CURL)
  http = std::make_unique<agent::CurlHttpClient>();
#endif

  auto backend = tui::make_local_backend(*client, http.get(), options.no_fallback ? 0 : 2);
  tui::TuiApp app(std::move(backend), "freecoder");
  return app.run();
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> args(argv + 1, argv + argc);

  if (args.empty()) {
    print_usage(std::cout);
    return EXIT_SUCCESS;
  }

  freecoder::sdk::ClientOptions options;
  options.log_level = freecoder::core::Log::Level::Warn;
  ProviderOptions provider;
  std::string server_url;
  std::string server_token;
  std::string session_id;
  std::string host = "127.0.0.1";
  std::uint16_t port = 8787;
  bool live_models = false;

  // Options may appear before or after the command; collect positionals.
  std::vector<std::string> positionals;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if (arg == "--plugin" && i + 1 < args.size()) {
      options.plugin_dir = args[++i];
      continue;
    }
    if (arg == "--session" && i + 1 < args.size()) {
      session_id = args[++i];
      continue;
    }
    if (arg == "--session-db" && i + 1 < args.size()) {
      options.session_db = args[++i];
      continue;
    }
    if (arg == "--server" && i + 1 < args.size()) {
      server_url = args[++i];
      continue;
    }
    if (arg == "--token" && i + 1 < args.size()) {
      server_token = args[++i];
      continue;
    }
    if (arg == "--host" && i + 1 < args.size()) {
      host = args[++i];
      continue;
    }
    if (arg == "--port" && i + 1 < args.size()) {
      try {
        port = static_cast<std::uint16_t>(std::stoi(args[++i]));
      } catch (const std::exception&) {
        std::cerr << "error: invalid --port value\n";
        return EXIT_FAILURE;
      }
      continue;
    }
    if (arg == "--provider" && i + 1 < args.size()) {
      provider.provider = args[++i];
      continue;
    }
    if (arg == "--endpoint" && i + 1 < args.size()) {
      provider.endpoint = args[++i];
      continue;
    }
    if (arg == "--api-key" && i + 1 < args.size()) {
      provider.api_key = args[++i];
      continue;
    }
    if (arg == "--model" && i + 1 < args.size()) {
      provider.model = args[++i];
      continue;
    }
    if (arg == "--no-fallback") {
      provider.no_fallback = true;
      continue;
    }
    if (arg == "--live") {
      live_models = true;
      continue;
    }
    positionals.push_back(arg);
  }
  if (server_token.empty()) {
    if (const char* value = std::getenv("FREECODER_SERVER_TOKEN"); value != nullptr) {
      server_token = value;
    }
  }
  if (const char* dir = std::getenv("FREECODER_PLUGIN_DIR"); dir != nullptr) {
    options.plugin_dir = dir;
  }
  if (provider.provider.empty()) {
    if (const char* value = std::getenv("FREECODER_PROVIDER"); value != nullptr) {
      provider.provider = value;
    }
  }
  if (provider.endpoint.empty()) {
    if (const char* value = std::getenv("FREECODER_BASE_URL"); value != nullptr) {
      provider.endpoint = value;
    }
  }
  if (provider.model.empty()) {
    if (const char* value = std::getenv("FREECODER_MODEL"); value != nullptr) {
      provider.model = value;
    }
  }
  if (provider.api_key.empty()) {
    std::string key;
    if (provider.provider == "openrouter") {
      key = freecoder::agent::openrouter_api_key_from_env();
    } else if (provider.provider == "anthropic") {
      if (const char* value = std::getenv("ANTHROPIC_API_KEY"); value != nullptr) {
        key = value;
      }
    } else {
      if (const char* value = std::getenv("FREECODER_API_KEY"); value != nullptr) {
        key = value;
      }
      if (key.empty()) {
        key = freecoder::agent::openrouter_api_key_from_env();
      }
      if (key.empty()) {
        if (const char* value = std::getenv("ANTHROPIC_API_KEY"); value != nullptr) {
          key = value;
        }
      }
    }
    provider.api_key = std::move(key);
  }

  if (positionals.empty()) {
    print_usage(std::cout);
    return EXIT_SUCCESS;
  }

  const std::string& first = positionals.front();
  if (first == "-h" || first == "--help") {
    print_usage(std::cout);
    return EXIT_SUCCESS;
  }
  if (first == "-v" || first == "--version") {
    std::cout << "freecoder " << freecoder::kVersion << "\n";
    return EXIT_SUCCESS;
  }

  std::vector<std::string> rest(positionals.begin() + 1, positionals.end());

  // `serve` starts a server; everything else may run locally or, when --server
  // is given, against a remote server.
  if (first == "serve") {
    try {
      return command_serve(host, port, provider, server_token);
    } catch (const std::exception& e) {
      std::cerr << "fatal: " << e.what() << "\n";
      return EXIT_FAILURE;
    }
  }

  if (first == "tui") {
    try {
      return command_tui(server_url, server_token, provider);
    } catch (const std::exception& e) {
      std::cerr << "fatal: " << e.what() << "\n";
      return EXIT_FAILURE;
    }
  }

  if (!server_url.empty()) {
#if defined(FREECODER_HAVE_CURL)
    try {
      freecoder::agent::CurlHttpClient http;
      freecoder::server::Client remote(server_url, http);
      remote.set_token(server_token);
      if (first == "info" || first == "health") {
        return remote_info(remote);
      }
      if (first == "tools") {
        return remote_tools(remote);
      }
      if (first == "models") {
        return remote_models(remote);
      }
      if (first == "call") {
        return remote_call(remote, rest);
      }
      if (first == "agent") {
        return remote_agent(remote, rest, provider, session_id);
      }
      if (first == "events") {
        return remote_events(remote, rest);
      }
      std::cerr << "error: unknown server command '" << first << "'\n";
      return EXIT_FAILURE;
    } catch (const std::exception& e) {
      std::cerr << "fatal: " << e.what() << "\n";
      return EXIT_FAILURE;
    }
#else
    std::cerr << "error: this build was compiled without libcurl support\n";
    return EXIT_FAILURE;
#endif
  }

  try {
    auto client_result = freecoder::sdk::Client::create(options);
    if (!client_result) {
      std::cerr << "error: " << client_result.error().message() << "\n";
      return EXIT_FAILURE;
    }
    auto client = std::move(*client_result);
    register_builtin_tools(*client);

    const auto started = client->start();
    if (!started) {
      std::cerr << "error: " << started.error().message() << "\n";
      return EXIT_FAILURE;
    }

    if (first == "info") {
      return command_info(*client);
    }
    if (first == "tools") {
      return command_tools(*client);
    }
    if (first == "models") {
      return command_models(live_models);
    }
    if (first == "sessions") {
      return command_sessions(*client);
    }
    if (first == "call") {
      return command_call(*client, rest);
    }
    if (first == "agent") {
      return command_agent(*client, rest, provider, session_id);
    }
    if (first == "run") {
      return command_run(*client);
    }

    std::cerr << "error: unknown command '" << first << "'\n\n";
    print_usage(std::cerr);
    return EXIT_FAILURE;
  } catch (const std::exception& e) {
    std::cerr << "fatal: " << e.what() << "\n";
    return EXIT_FAILURE;
  }
}
