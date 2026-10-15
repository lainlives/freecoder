#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "freecoder/core/result.hpp"
#include "freecoder/plugin/context.hpp"
#include "freecoder/plugin/plugin.hpp"
#include "freecoder/plugin/registry.hpp"

namespace freecoder::core {
class Config;
}  // namespace freecoder::core

namespace freecoder::plugin {

/// Loads, tracks and tears down plugins.
///
/// The manager supports two sources:
///   * statically linked plugins registered via `register_static`
///   * dynamically loaded shared objects discovered via `load_directory`
///
/// Dynamic plugins must export the C ABI declared in `freecoder/plugin/abi.h`.
class PluginManager {
 public:
  PluginManager(ToolRegistry& tools, std::shared_ptr<core::EventBus> bus,
                const core::Config* config);
  ~PluginManager();

  PluginManager(const PluginManager&) = delete;
  PluginManager& operator=(const PluginManager&) = delete;

  /// Register an already-constructed, statically linked plugin.
  core::Status register_static(std::shared_ptr<IPlugin> plugin);

  /// Load a single dynamic plugin from a shared library path.
  core::Status load_library(const std::filesystem::path& library_path);

  /// Discover and load every dynamic plugin in a directory.
  core::Status load_directory(const std::filesystem::path& dir);

  /// Initialize all registered plugins in dependency order.
  core::Status initialize_all();

  /// Shut down and unload every plugin (reverse order). Idempotent.
  core::Status shutdown_all();

  /// Metadata for all loaded plugins, sorted by id.
  [[nodiscard]] std::vector<PluginMetadata> list() const;

  [[nodiscard]] std::size_t size() const noexcept { return order_.size(); }

 private:
  struct Loaded {
    std::shared_ptr<IPlugin> plugin;
    void* handle = nullptr;             ///< dlopen handle, or null for static plugins.
    std::vector<std::string> tool_ids;  ///< Tools registered by this plugin.
  };

  /// Topologically order plugin ids so dependencies initialize first.
  [[nodiscard]] core::Result<std::vector<std::string>> resolve_order() const;

  ToolRegistry& tools_;
  std::shared_ptr<core::EventBus> bus_;
  const core::Config* config_;
  std::unordered_map<std::string, Loaded> plugins_;
  std::vector<std::string> order_;
  bool initialized_ = false;
};

}  // namespace freecoder::plugin
