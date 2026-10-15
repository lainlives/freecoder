#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "freecoder/agent/llama_cpp.hpp"
#include "freecoder/agent/openai_compat.hpp"
#include "freecoder/agent/provider.hpp"
#include "freecoder/agent/registry.hpp"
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
  bool no_fallback = false;

  [[nodiscard]] bool configured() const noexcept { return !provider.empty() || !endpoint.empty(); }
};

void print_usage(std::ostream& out) {
  out << "freecoder " << freecoder::kVersion << " — a C++ agent runtime and plugin platform\n\n"
      << "Usage: freecoder [command] [options]\n\n"
      << "Commands:\n"
      << "  info                 Show version, config sources and tool count\n"
      << "  tools                List registered tools\n"
      << "  models               List known models from the registry\n"
      << "  call <id> [json]     Invoke a tool with a JSON input object\n"
      << "  agent <prompt>       Run the agent loop (mock model by default)\n"
      << "  run [--plugin DIR]   Start the engine (loads plugins) and idle\n\n"
      << "Options:\n"
      << "  -h, --help           Show this help\n"
      << "  -v, --version        Show version\n"
      << "  --provider NAME      Provider: openrouter|anthropic|llama|llamacpp|openai\n"
      << "  --endpoint URL       Base URL for an OpenAI-compatible endpoint\n"
      << "  --api-key KEY        API key (or OPENROUTER_API_KEY / ANTHROPIC_API_KEY)\n"
      << "  --model NAME         Model name (or GGUF path for --provider llamacpp)\n"
      << "  --no-fallback        Disable automatic model fallbacks\n";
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

int command_models() {
  using namespace freecoder::agent;
  const ModelRegistry registry = ModelRegistry::with_defaults();
  for (const auto& model : registry.list()) {
    std::cout << model.id << "  [" << model.provider << "]";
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
    if (arg == "--no-fallback") {
      provider.no_fallback = true;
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
    const char* key = nullptr;
    if (provider.provider == "openrouter") {
      key = std::getenv("OPENROUTER_API_KEY");
    } else if (provider.provider == "anthropic") {
      key = std::getenv("ANTHROPIC_API_KEY");
    } else {
      key = std::getenv("FREECODER_API_KEY");
      if (key == nullptr) {
        key = std::getenv("OPENROUTER_API_KEY");
      }
      if (key == nullptr) {
        key = std::getenv("ANTHROPIC_API_KEY");
      }
    }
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
    if (first == "models") {
      return command_models();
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
