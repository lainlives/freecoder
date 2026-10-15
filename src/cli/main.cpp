#include <cstdlib>
#include <exception>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "freecoder/core/log.hpp"
#include "freecoder/plugin/tool.hpp"
#include "freecoder/sdk/client.hpp"
#include "freecoder/version.hpp"

namespace {

using nlohmann::json;

void print_usage(std::ostream& out) {
  out << "freecoder " << freecoder::kVersion << " — a C++ agent runtime and plugin platform\n\n"
      << "Usage: freecoder [command] [options]\n\n"
      << "Commands:\n"
      << "  info                 Show version, config sources and tool count\n"
      << "  tools                List registered tools\n"
      << "  call <id> [json]     Invoke a tool with a JSON input object\n"
      << "  run [--plugin DIR]  Start the engine (loads plugins) and idle\n\n"
      << "Options:\n"
      << "  -h, --help           Show this help\n"
      << "  -v, --version        Show version\n";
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

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> args(argv + 1, argv + argc);

  if (args.empty()) {
    print_usage(std::cout);
    return EXIT_SUCCESS;
  }

  freecoder::sdk::ClientOptions options;
  options.log_level = freecoder::core::Log::Level::Warn;

  // Options may appear before or after the command; collect positionals.
  std::vector<std::string> positionals;
  for (std::size_t i = 0; i < args.size(); ++i) {
    if (args[i] == "--plugin" && i + 1 < args.size()) {
      options.plugin_dir = args[++i];
      continue;
    }
    positionals.push_back(args[i]);
  }
  if (const char* dir = std::getenv("FREECODER_PLUGIN_DIR"); dir != nullptr) {
    options.plugin_dir = dir;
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
