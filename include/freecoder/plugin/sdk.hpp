#pragma once

#include <string>
#include <vector>

#include "freecoder/plugin/abi.h"
#include "freecoder/plugin/plugin.hpp"

namespace freecoder::plugin {

/// Convenience base class for C++ plugins.
///
/// Subclasses implement `metadata()` and `setup()`; `PluginBase` supplies the
/// standard `initialize`/`shutdown` plumbing and validates the context. Pair it
/// with `FREECODER_DEFINE_PLUGIN` to emit the shared-library entry points.
class PluginBase : public IPlugin {
 public:
  /// Register tools and subscribe to events. Return a failure status to abort
  /// initialization.
  [[nodiscard]] virtual core::Status setup(PluginContext& ctx) = 0;

  [[nodiscard]] core::Status initialize(PluginContext& ctx) final {
    if (!ctx.valid()) {
      return core::fail(core::ErrorCode::FailedPrecondition, "plugin context is not fully wired");
    }
    return setup(ctx);
  }

  [[nodiscard]] core::Status shutdown() override { return {}; }
};

namespace detail {

/// Owns the C-string storage backing a plugin's static metadata table.
///
/// The strings point into the plugin's static `PluginMetadata`, which lives for
/// the lifetime of the process, so no copies are required.
inline const freecoder_plugin_metadata& build_metadata_table(const PluginMetadata& meta) {
  struct Holder {
    std::vector<const char*> dependencies;
    freecoder_plugin_metadata table{};
  };
  static Holder holder;
  static bool initialized = false;
  if (!initialized) {
    holder.dependencies.reserve(meta.dependencies.size() + 1);
    for (const auto& dependency : meta.dependencies) {
      holder.dependencies.push_back(dependency.c_str());
    }
    holder.dependencies.push_back(nullptr);
    holder.table.abi_version = FREECODER_PLUGIN_ABI_VERSION;
    holder.table.id = meta.id.c_str();
    holder.table.name = meta.name.c_str();
    holder.table.version = meta.version.c_str();
    holder.table.author = meta.author.c_str();
    holder.table.description = meta.description.c_str();
    holder.table.dependencies = holder.dependencies.data();
    holder.table.dependency_count = meta.dependencies.size();
    initialized = true;
  }
  return holder.table;
}

}  // namespace detail

}  // namespace freecoder::plugin

/// Emit the three C ABI entry points for a plugin type.
///
/// `PluginType` must be default-constructible and implement
/// `freecoder::plugin::IPlugin` (usually by deriving from `PluginBase`); its
/// constructor should be side-effect free, since one temporary instance is
/// created to read the static metadata. `Symbol` is a unique identifier
/// fragment used to name the exported C functions.
///
/// Usage:
/// ```cpp
/// class MyPlugin final : public freecoder::plugin::PluginBase { ... };
/// FREECODER_DEFINE_PLUGIN(MyPlugin, my_plugin)
/// ```
#define FREECODER_DEFINE_PLUGIN(PluginType, Symbol)                                               \
  namespace {                                                                                     \
  const freecoder_plugin_metadata& Symbol##_metadata_table() {                                    \
    static const freecoder_plugin_metadata metadata =                                             \
        freecoder::plugin::detail::build_metadata_table(PluginType{}.metadata());                 \
    return metadata;                                                                              \
  }                                                                                               \
  }                                                                                               \
  extern "C" {                                                                                    \
  freecoder_plugin_instance* Symbol##_create() {                                                  \
    return reinterpret_cast<freecoder_plugin_instance*>(new PluginType());                        \
  }                                                                                               \
  void Symbol##_destroy(freecoder_plugin_instance* instance) {                                    \
    delete reinterpret_cast<PluginType*>(instance);                                               \
  }                                                                                               \
  const freecoder_plugin_metadata* Symbol##_metadata() {                                          \
    return &Symbol##_metadata_table();                                                            \
  }                                                                                               \
  const freecoder_plugin_entrypoint Symbol##_entry{FREECODER_PLUGIN_ABI_VERSION, Symbol##_create, \
                                                   Symbol##_destroy, Symbol##_metadata};          \
  FREECODER_EXPORT const freecoder_plugin_entrypoint* freecoder_plugin_entry() {                  \
    return &Symbol##_entry;                                                                       \
  }                                                                                               \
  }
