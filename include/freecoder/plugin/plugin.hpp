#pragma once

#include <string>
#include <vector>

#include "freecoder/core/result.hpp"
#include "freecoder/plugin/context.hpp"

namespace freecoder::plugin {

/// Identity and compatibility metadata for a plugin.
struct PluginMetadata {
  std::string id;           ///< Reverse-DNS style unique id, e.g. "dev.freecoder.git".
  std::string name;         ///< Human-readable name.
  std::string version;      ///< SemVer string.
  std::string author;       ///< Author or organization.
  std::string description;  ///< Short summary.
  std::vector<std::string> dependencies{};  ///< Other plugin ids this depends on.
};

/// The interface every plugin implements.
///
/// Lifecycle: the engine constructs the plugin, calls `initialize` once after
/// all dependencies are satisfied, and calls `shutdown` exactly once before the
/// plugin object is destroyed.
class IPlugin {
 public:
  IPlugin() = default;
  virtual ~IPlugin() = default;

  IPlugin(const IPlugin&) = delete;
  IPlugin& operator=(const IPlugin&) = delete;

  [[nodiscard]] virtual const PluginMetadata& metadata() const noexcept = 0;

  /// Register tools and subscribe to events. Called once.
  [[nodiscard]] virtual core::Status initialize(PluginContext& ctx) = 0;

  /// Release resources. Must be idempotent. Called once.
  [[nodiscard]] virtual core::Status shutdown() = 0;
};

}  // namespace freecoder::plugin
