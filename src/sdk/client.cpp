#include "freecoder/sdk/client.hpp"

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "freecoder/core/log.hpp"
#include "freecoder/mcp/bridge.hpp"
#include "freecoder/mcp/transport.hpp"
#include "freecoder/version.hpp"

namespace freecoder::sdk {

std::filesystem::path default_session_db_path() {
  if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
    return std::filesystem::path(home) / ".freecoder" / "sessions.db";
  }
  return std::filesystem::path(".freecoder") / "sessions.db";
}

Client::Client(ClientOptions options)
    : options_(std::move(options)),
      bus_(core::EventBus::create()),
      plugins_(std::make_unique<plugin::PluginManager>(tools_, bus_, &config_)) {}

core::Result<std::unique_ptr<Client>> Client::create(ClientOptions options) {
  core::Log::init(freecoder::kName, options.log_level);

  auto config = core::Config::load(options.project_root);
  if (!config) {
    return std::unexpected(config.error());
  }

  auto client = std::unique_ptr<Client>(new Client(std::move(options)));
  client->config_ = std::move(*config);
  return client;
}

Client::~Client() {
  // A destructor must never let an exception escape; stop() is expected not to
  // throw, but log defensively if it ever does.
  try {
    if (auto stopped = stop(); !stopped) {
      core::Log::logger()->debug("client teardown: {}", stopped.error().message());
    }
  } catch (const std::exception& e) {
    core::Log::logger()->debug("client teardown error: {}", e.what());
  } catch (...) {
    core::Log::logger()->debug("client teardown error: unknown exception");
  }
}

core::Status Client::start() {
  if (running_) {
    return {};
  }

  if (options_.load_plugins) {
    if (auto allowed = config_.find("plugins.allowed_capabilities");
        allowed && allowed->is_array()) {
      std::vector<std::string> capabilities;
      capabilities.reserve(allowed->size());
      for (const auto& entry : *allowed) {
        if (entry.is_string()) {
          capabilities.push_back(entry.get<std::string>());
        }
      }
      plugins_->set_allowed_capabilities(std::move(capabilities));
    }
    if (options_.plugin_dir) {
      const auto status = plugins_->load_directory(*options_.plugin_dir);
      if (!status) {
        return status;
      }
    }
    const auto init = plugins_->initialize_all();
    if (!init) {
      return init;
    }
  }

  if (auto mcp_status = load_mcp_servers(); !mcp_status) {
    core::Log::logger()->warn("MCP loading reported: {}", mcp_status.error().message());
  }

  running_ = true;
  bus_->publish(
      core::Event{"engine.started", {{"version", freecoder::kVersion}, {"tools", tools_.size()}}});
  return {};
}

core::Status Client::load_mcp_servers() {
  auto servers = config_.find("mcp.servers");
  if (!servers || !servers->is_array()) {
    return {};
  }

  for (const auto& entry : *servers) {
    if (!entry.is_object()) {
      continue;
    }
    const std::string name = entry.value("name", std::string("mcp"));

    std::unique_ptr<mcp::McpTransport> transport;
    if (entry.contains("command") && entry.at("command").is_array()) {
      std::vector<std::string> command;
      for (const auto& part : entry.at("command")) {
        if (part.is_string()) {
          command.push_back(part.get<std::string>());
        }
      }
      if (!command.empty()) {
        transport = std::make_unique<mcp::StdioTransport>(std::move(command));
      }
    } else if (entry.contains("url") && entry.at("url").is_string()) {
#if defined(FREECODER_HAVE_CURL)
      if (!mcp_http_) {
        mcp_http_ = std::make_unique<agent::CurlHttpClient>();
      }
      transport =
          std::make_unique<mcp::HttpTransport>(entry.at("url").get<std::string>(), *mcp_http_);
#else
      core::Log::logger()->warn("MCP server '{}' skipped (no libcurl)", name);
      continue;
#endif
    }

    if (!transport) {
      core::Log::logger()->warn("MCP server '{}' has no command or url", name);
      continue;
    }

    auto client = std::make_unique<mcp::McpClient>(std::move(transport), "freecoder");
    if (auto init = client->initialize(); !init) {
      core::Log::logger()->warn("MCP server '{}' failed to initialize: {}", name,
                                init.error().message());
      continue;
    }
    auto count = mcp::register_tools(*client, tools_, name);
    if (!count) {
      core::Log::logger()->warn("MCP server '{}' tools failed: {}", name, count.error().message());
      continue;
    }
    core::Log::logger()->info("MCP server '{}' registered {} tool(s)", name, *count);
    mcp_clients_.push_back(std::move(client));
  }
  return {};
}

core::Status Client::stop() {
  if (!running_) {
    return {};
  }
  bus_->publish(core::Event{"engine.stopping", core::Event::json::object()});
  const auto status = plugins_->shutdown_all();
  running_ = false;
  bus_->publish(core::Event{"engine.stopped", core::Event::json::object()});
  return status;
}

core::Result<plugin::ToolResult> Client::call_tool(std::string_view id, const nlohmann::json& input,
                                                   core::CancellationToken cancellation) {
  auto tool = tools_.find(id);
  if (!tool) {
    return core::fail(core::ErrorCode::NotFound, "unknown tool: " + std::string(id));
  }
  // The session store is exposed to tools, but `call_tool` has no active
  // session id; session-bound tools report a precondition error instead.
  plugin::ToolContext ctx{&config_,        bus_,   std::move(cancellation), nullptr, &tools_,
                          session_store(), nullptr};
  return tool->invoke(input, ctx);
}

core::EventBus& Client::bus() noexcept {
  return *bus_;
}
plugin::ToolRegistry& Client::tools() noexcept {
  return tools_;
}
plugin::PluginManager& Client::plugins() noexcept {
  return *plugins_;
}
const core::Config& Client::config() const noexcept {
  return config_;
}

void Client::merge_config(const nlohmann::json& overlay) {
  config_.merge(overlay);
}

namespace {

/// Assign `value` at the dotted `path`, creating intermediate objects.
void set_nested(nlohmann::json& target, const std::string& path, nlohmann::json value) {
  const auto dot = path.find('.');
  if (dot == std::string::npos) {
    target[path] = std::move(value);
    return;
  }
  const std::string head = path.substr(0, dot);
  const std::string rest = path.substr(dot + 1);
  if (!target.contains(head) || !target[head].is_object()) {
    target[head] = nlohmann::json::object();
  }
  set_nested(target[head], rest, std::move(value));
}

}  // namespace

core::Status Client::persist_config(const std::vector<std::string>& keys,
                                    std::filesystem::path* written) {
  namespace fs = std::filesystem;

  // Prefer an existing config file so the loader keeps reading our changes.
  fs::path path;
  for (const char* name : {"freecoder.json", "freecoder.jsonc", "config.json", "config.jsonc"}) {
    const auto candidate = options_.project_root / name;
    std::error_code ec;
    if (fs::is_regular_file(candidate, ec)) {
      path = candidate;
      break;
    }
  }
  if (path.empty()) {
    path = options_.project_root / "freecoder.jsonc";
  }

  nlohmann::json document = nlohmann::json::object();
  std::error_code ec;
  if (fs::exists(path, ec)) {
    std::ifstream input(path, std::ios::binary);
    if (input) {
      std::ostringstream buffer;
      buffer << input.rdbuf();
      try {
        document = nlohmann::json::parse(buffer.str(), nullptr, /*allow_exceptions=*/true,
                                         /*ignore_comments=*/true);
      } catch (const nlohmann::json::parse_error& e) {
        return core::fail(core::ErrorCode::InvalidArgument,
                          "cannot update " + path.string() + ": " + e.what());
      }
    }
  }
  if (!document.is_object()) {
    document = nlohmann::json::object();
  }

  for (const auto& key : keys) {
    if (auto value = config_.find(key)) {
      set_nested(document, key, *value);
    }
  }

  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    return core::fail(core::ErrorCode::Unavailable, "cannot write " + path.string());
  }
  output << document.dump(2) << "\n";
  if (!output) {
    return core::fail(core::ErrorCode::Internal, "failed writing " + path.string());
  }
  if (written != nullptr) {
    *written = path;
  }
  return {};
}

core::Status Client::ensure_session_store() {
  if (session_) {
    return {};
  }
  // An explicit --session-db always wins.
  if (options_.session_db) {
    auto store = agent::SessionStore::open(*options_.session_db);
    if (!store) {
      return std::unexpected(store.error());
    }
    session_ = std::move(*store);
    return {};
  }

  // Otherwise persist by default under ~/.freecoder unless disabled.
  bool persist = options_.persist_sessions;
  if (auto value = config_.find("session.persist"); value && value->is_boolean()) {
    persist = value->get<bool>();
  }
  if (persist) {
    const std::filesystem::path path = default_session_db_path();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (auto store = agent::SessionStore::open(path); store) {
      session_ = std::move(*store);
      return {};
    } else {
      // Fall back to in-memory so a build without SQLite (or an unwritable
      // home) still runs; an explicit --session-db still fails hard above.
      core::Log::logger()->warn("session store unavailable at {}: {}; sessions will not persist",
                                path.string(), store.error().message());
    }
  }
  session_ = agent::SessionStore::in_memory();
  return {};
}

core::Result<agent::AgentRun> Client::run_agent(agent::ModelProvider& model,
                                                std::vector<agent::Message> initial,
                                                agent::AgentConfig config,
                                                core::CancellationToken cancellation) {
  if (!running_) {
    auto started = start();
    if (!started) {
      return std::unexpected(started.error());
    }
  }

  auto session_status = ensure_session_store();
  if (!session_status) {
    return std::unexpected(session_status.error());
  }

  if (config.session_id.empty() && session_ != nullptr) {
    auto created = session_->create_session({{"model", config.model}});
    if (!created) {
      return std::unexpected(created.error());
    }
    config.session_id = *created;
  }

  if (!scheduler_) {
    scheduler_ = std::make_unique<core::Scheduler>();
  }

  agent::AgentDependencies deps;
  deps.model = &model;
  deps.tools = &tools_;
  deps.config = &config_;
  deps.bus = bus_;
  deps.scheduler = scheduler_.get();
  deps.session = session_.get();

  agent::Agent agent(std::move(deps));
  return agent.run(std::move(initial), config, cancellation);
}

core::Result<agent::AgentRun> Client::continue_session(agent::ModelProvider& model,
                                                       const std::string& session_id,
                                                       std::string prompt,
                                                       agent::AgentConfig config,
                                                       core::CancellationToken cancellation) {
  auto status = ensure_session_store();
  if (!status) {
    return std::unexpected(status.error());
  }

  std::vector<agent::Message> initial;
  if (session_ != nullptr && session_->has_session(session_id)) {
    auto prior = session_->messages(session_id);
    if (!prior) {
      return std::unexpected(prior.error());
    }
    initial = std::move(*prior);
  }
  initial.push_back(agent::Message::text_message(agent::Role::User, std::move(prompt)));
  config.session_id = session_id;
  return run_agent(model, std::move(initial), config, cancellation);
}

}  // namespace freecoder::sdk
