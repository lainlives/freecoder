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

core::Result<plugin::ToolResult> Client::call_tool(std::string_view id,
                                                   const nlohmann::json& input) {
  auto tool = tools_.find(id);
  if (!tool) {
    return core::fail(core::ErrorCode::NotFound, "unknown tool: " + std::string(id));
  }
  plugin::ToolContext ctx{&config_, bus_, nullptr};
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

}  // namespace freecoder::sdk
