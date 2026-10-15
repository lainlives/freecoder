#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "freecoder/agent/openai_compat.hpp"
#include "freecoder/agent/transport.hpp"
#include "freecoder/core/log.hpp"
#include "freecoder/plugin/tool.hpp"
#include "freecoder/sdk/client.hpp"
#include "freecoder/version.hpp"

namespace {

using nlohmann::json;

/// Provider selection collected from CLI flags and the environment.
struct ProviderOptions {
  std::string provider;
  std::string endpoint;
  std::string api_key;
  std::string model;

  [[nodiscard]] bool configured() const noexcept { return !provider.empty() || !endpoint.empty(); }
};

void print_usage(std::ostream& out) {
  out << "freecoder " << freecoder::kVersion << " — a C++ agent runtime and plugin platform\n\n"
      << "Usage: freecoder [command] [options]\n\n"
      << "Commands:\n"
      << "  info                 Show version, config sources and tool count\n"
      << "  tools                List registered tools\n"
      << "  call <id> [json]     Invoke a tool with a JSON input object\n"
      << "  agent <prompt>       Run the agent loop (mock model by default)\n"
      << "  run [--plugin DIR]   Start the engine (loads plugins) and idle\n\n"
      << "Options:\n"
      << "  -h, --help           Show this help\n"
      << "  -v, --version        Show version\n"
      << "  --provider NAME      Model provider: openrouter | llama | openai\n"
      << "  --endpoint URL       Base URL for an OpenAI-compatible endpoint\n"
      << "  --api-key KEY        API key (or OPENROUTER_API_KEY / FREECODER_API_KEY)\n"
      << "  --model NAME         Model name (or FREECODER_MODEL)\n";
}

/// A tiny built-in tool so the CLI is useful before any plugin is loaded.
void register_builtin_tools(freecoder::plugin::ToolRegistry& registry) {
  freecoder::plugin::ToolDescriptor echo;
  echo.id = "core.echo";
  echo.name = "Echo";
  echo.description = "Returns the provided input unchanged.";
  echo.input_schema = {{"type", "object"}};
  echo.capabilities = {"pure"};

  (void)registry.add(
      freecoder::plugin::make_tool(std::move(echo),
                                   [](const json& input, freecoder::plugin::ToolContext&)
                                       -> freecoder::core::Result<freecoder::plugin::ToolResult> {
                                     return freecoder::plugin::ToolResult{.output = input};
                                   }));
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
  (void)client.stop();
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
                  const ProviderOptions& options) {
  using namespace freecoder::agent;

  const std::string prompt = args.empty() ? "hello from freecoder" : args.front();

  // Resolve which provider to use: explicit flags/env first, then the layered
  // application config; otherwise fall back to the built-in mock model.
  std::unique_ptr<HttpClient> http;
  std::unique_ptr<ModelProvider> model;
  {
    OpenAICompatConfig provider_config;
    bool use_remote = false;

    if (options.configured()) {
      if (options.provider == "openrouter" || options.provider == "open-router") {
        provider_config = openrouter_config(options.api_key, options.model);
      } else if (options.provider == "llama" || options.provider == "llama-server") {
        provider_config = llama_server_config(
            options.endpoint.empty() ? "http://127.0.0.1:8080/v1" : options.endpoint,
            options.model);
      } else {
        provider_config.id = options.provider.empty() ? "openai" : options.provider;
        provider_config.base_url =
            options.endpoint.empty() ? "http://127.0.0.1:8080/v1" : options.endpoint;
        provider_config.api_key = options.api_key;
        provider_config.model = options.model;
      }
      if (!options.endpoint.empty()) {
        provider_config.base_url = options.endpoint;
      }
      if (!options.api_key.empty()) {
        provider_config.api_key = options.api_key;
      }
      if (!options.model.empty()) {
        provider_config.model = options.model;
      }
      use_remote = true;
    } else if (auto from_config = openai_config_from(client.config()); from_config) {
      provider_config = *from_config;
      use_remote = true;
    }

    if (use_remote) {
      if (provider_config.model.empty()) {
        std::cerr << "error: a model name is required (pass --model)\n";
        return EXIT_FAILURE;
      }
#if defined(FREECODER_HAVE_CURL)
      http = std::make_unique<CurlHttpClient>();
      model = std::make_unique<OpenAICompatibleProvider>(provider_config, *http, client.bus_ptr());
      std::cerr << "using provider '" << provider_config.id << "' at "
                << provider_config.completions_url() << "\n";
#else
      std::cerr << "error: this build was compiled without libcurl support\n";
      return EXIT_FAILURE;
#endif
    } else {
      model = std::make_unique<MockModel>();
    }
  }

  AgentConfig config;
  config.model = std::string(model->id());
  config.max_steps = 8;

  std::vector<Message> initial{Message::text_message(Role::User, prompt)};

  auto run = client.run_agent(*model, std::move(initial), config);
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

  // Options may appear before or after the command; collect positionals.
  std::vector<std::string> positionals;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if (arg == "--plugin" && i + 1 < args.size()) {
      options.plugin_dir = args[++i];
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
    positionals.push_back(arg);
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
    const char* key = provider.provider == "openrouter" ? std::getenv("OPENROUTER_API_KEY")
                                                        : std::getenv("FREECODER_API_KEY");
    if (key != nullptr) {
      provider.api_key = key;
    }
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

  try {
    auto client_result = freecoder::sdk::Client::create(options);
    if (!client_result) {
      std::cerr << "error: " << client_result.error().message() << "\n";
      return EXIT_FAILURE;
    }
    auto client = std::move(*client_result);
    register_builtin_tools(client->tools());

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
    if (first == "call") {
      return command_call(*client, rest);
    }
    if (first == "agent") {
      return command_agent(*client, rest, provider);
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
