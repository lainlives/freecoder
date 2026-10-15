#include "freecoder/sdk/client.hpp"

#include <memory>
#include <utility>

#include "freecoder/core/log.hpp"
#include "freecoder/version.hpp"

namespace freecoder::sdk {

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
  (void)stop();
}

core::Status Client::start() {
  if (running_) {
    return {};
  }

  if (options_.load_plugins) {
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

  running_ = true;
  bus_->publish(
      core::Event{"engine.started", {{"version", freecoder::kVersion}, {"tools", tools_.size()}}});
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
  plugin::ToolContext ctx{&config_, bus_, std::move(cancellation)};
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

core::Status Client::ensure_session_store() {
  if (session_) {
    return {};
  }
  if (options_.session_db) {
    auto store = agent::SessionStore::open(*options_.session_db);
    if (!store) {
      return std::unexpected(store.error());
    }
    session_ = std::move(*store);
  } else {
    session_ = agent::SessionStore::in_memory();
  }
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

}  // namespace freecoder::sdk
