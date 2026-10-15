#include "freecoder/plugin/manager.hpp"

#include <algorithm>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "freecoder/core/config.hpp"
#include "freecoder/core/log.hpp"
#include "freecoder/plugin/abi.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace freecoder::plugin {
namespace {

#if defined(_WIN32)
using LibraryHandle = HMODULE;

LibraryHandle open_library(const std::filesystem::path& path, std::string& err) {
  LibraryHandle handle = ::LoadLibraryW(path.wstring().c_str());
  if (handle == nullptr) {
    err = "LoadLibrary failed for " + path.string();
  }
  return handle;
}

void close_library(LibraryHandle handle) {
  if (handle != nullptr) {
    ::FreeLibrary(handle);
  }
}

void* load_symbol(LibraryHandle handle, const char* name) {
  return reinterpret_cast<void*>(::GetProcAddress(handle, name));
}
#else
using LibraryHandle = void*;

LibraryHandle open_library(const std::filesystem::path& path, std::string& err) {
  ::dlerror();  // clear stale error
  LibraryHandle handle = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (handle == nullptr) {
    const char* message = ::dlerror();
    err = message != nullptr ? message : "dlopen failed";
  }
  return handle;
}

void close_library(LibraryHandle handle) {
  if (handle != nullptr) {
    ::dlclose(handle);
  }
}

void* load_symbol(LibraryHandle handle, const char* name) {
  return ::dlsym(handle, name);
}
#endif

[[nodiscard]] PluginMetadata to_metadata(const freecoder_plugin_metadata& raw) {
  PluginMetadata metadata;
  if (raw.id != nullptr) {
    metadata.id = raw.id;
  }
  if (raw.name != nullptr) {
    metadata.name = raw.name;
  }
  if (raw.version != nullptr) {
    metadata.version = raw.version;
  }
  if (raw.author != nullptr) {
    metadata.author = raw.author;
  }
  if (raw.description != nullptr) {
    metadata.description = raw.description;
  }
  for (std::size_t i = 0; i < raw.dependency_count && raw.dependencies != nullptr; ++i) {
    if (raw.dependencies[i] != nullptr) {
      metadata.dependencies.emplace_back(raw.dependencies[i]);
    }
  }
  return metadata;
}

/// Ids of every tool currently registered.
[[nodiscard]] std::unordered_set<std::string> snapshot_tool_ids(const ToolRegistry& registry) {
  std::unordered_set<std::string> ids;
  for (const auto& descriptor : registry.list()) {
    ids.insert(descriptor.id);
  }
  return ids;
}

}  // namespace

PluginManager::PluginManager(ToolRegistry& tools, std::shared_ptr<core::EventBus> bus,
                             const core::Config* config)
    : tools_(tools), bus_(std::move(bus)), config_(config) {}

PluginManager::~PluginManager() {
  const auto status = shutdown_all();
  if (!status) {
    core::Log::logger()->warn("plugin shutdown reported: {}", status.error().message());
  }
}

core::Status PluginManager::register_static(std::shared_ptr<IPlugin> plugin) {
  if (!plugin) {
    return core::fail(core::ErrorCode::InvalidArgument, "cannot register a null plugin");
  }
  const std::string id = plugin->metadata().id;
  if (id.empty()) {
    return core::fail(core::ErrorCode::InvalidArgument, "plugin metadata id must not be empty");
  }
  if (plugins_.contains(id)) {
    return core::fail(core::ErrorCode::AlreadyExists, "plugin already registered: " + id);
  }
  Loaded loaded;
  loaded.plugin = std::move(plugin);
  loaded.handle = nullptr;
  plugins_.emplace(id, std::move(loaded));
  order_.push_back(id);
  return {};
}

core::Status PluginManager::load_library(const std::filesystem::path& library_path) {
  std::string error;
  LibraryHandle handle = open_library(library_path, error);
  if (handle == nullptr) {
    return core::fail(core::ErrorCode::Unavailable,
                      "failed to load plugin " + library_path.string() + ": " + error);
  }

  auto* entry_fn = reinterpret_cast<freecoder_plugin_entry_fn>(
      load_symbol(handle, FREECODER_PLUGIN_ENTRY_SYMBOL));
  if (entry_fn == nullptr) {
    close_library(handle);
    return core::fail(core::ErrorCode::InvalidArgument,
                      library_path.string() + " does not export " FREECODER_PLUGIN_ENTRY_SYMBOL);
  }

  const freecoder_plugin_entrypoint* entry = entry_fn();
  if (entry == nullptr || entry->create == nullptr || entry->destroy == nullptr) {
    close_library(handle);
    return core::fail(core::ErrorCode::InvalidArgument,
                      "plugin entry point is incomplete: " + library_path.string());
  }
  if (entry->abi_version != FREECODER_PLUGIN_ABI_VERSION) {
    close_library(handle);
    return core::fail(core::ErrorCode::FailedPrecondition,
                      "plugin ABI mismatch (host " + std::to_string(FREECODER_PLUGIN_ABI_VERSION) +
                          ", plugin " + std::to_string(entry->abi_version) +
                          "): " + library_path.string());
  }

  freecoder_plugin_instance* raw = entry->create();
  if (raw == nullptr) {
    close_library(handle);
    return core::fail(core::ErrorCode::Internal,
                      "plugin create() returned null: " + library_path.string());
  }

  // The convention of this ABI is that the opaque instance *is* an IPlugin.
  auto* plugin_ptr = reinterpret_cast<IPlugin*>(raw);
  const PluginMetadata metadata =
      entry->metadata != nullptr ? to_metadata(*entry->metadata()) : plugin_ptr->metadata();
  if (metadata.id.empty()) {
    entry->destroy(raw);
    close_library(handle);
    return core::fail(core::ErrorCode::InvalidArgument,
                      "plugin reports an empty id: " + library_path.string());
  }

  const freecoder_plugin_destroy_fn destroy = entry->destroy;
  std::shared_ptr<IPlugin> plugin(plugin_ptr, [destroy](IPlugin* owned) {
    destroy(reinterpret_cast<freecoder_plugin_instance*>(owned));
  });

  if (plugins_.contains(metadata.id)) {
    close_library(handle);
    return core::fail(core::ErrorCode::AlreadyExists, "plugin already registered: " + metadata.id);
  }

  Loaded loaded;
  loaded.plugin = std::move(plugin);
  loaded.handle = handle;
  plugins_.emplace(metadata.id, std::move(loaded));
  order_.push_back(metadata.id);
  return {};
}

core::Status PluginManager::load_directory(const std::filesystem::path& dir) {
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec)) {
    return core::fail(core::ErrorCode::NotFound, "plugin directory not found: " + dir.string());
  }
  std::vector<std::filesystem::path> candidates;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (!entry.is_regular_file()) {
      continue;
    }
    const auto ext = entry.path().extension().string();
#if defined(_WIN32)
    if (ext == ".dll") {
      candidates.push_back(entry.path());
    }
#elif defined(__APPLE__)
    if (ext == ".dylib" || ext == ".so") {
      candidates.push_back(entry.path());
    }
#else
    if (ext == ".so") {
      candidates.push_back(entry.path());
    }
#endif
  }
  std::sort(candidates.begin(), candidates.end());

  for (const auto& library : candidates) {
    const auto status = load_library(library);
    if (!status) {
      core::Log::logger()->warn("skipping plugin {}: {}", library.string(),
                                status.error().message());
    }
  }
  return {};
}

core::Result<std::vector<std::string>> PluginManager::resolve_order() const {
  // Kahn's algorithm over the dependency graph, preserving insertion order for
  // nodes with no ordering constraint.
  std::unordered_map<std::string, std::size_t> indegree;
  std::unordered_map<std::string, std::vector<std::string>> dependents;

  for (const auto& id : order_) {
    indegree.emplace(id, 0);
  }
  for (const auto& id : order_) {
    for (const auto& dependency : plugins_.at(id).plugin->metadata().dependencies) {
      if (!plugins_.contains(dependency)) {
        return core::fail(core::ErrorCode::FailedPrecondition,
                          "plugin '" + id + "' depends on missing plugin '" + dependency + "'");
      }
      dependents[dependency].push_back(id);
      indegree[id] += 1;
    }
  }

  std::vector<std::string> ready;
  for (const auto& id : order_) {
    if (indegree[id] == 0) {
      ready.push_back(id);
    }
  }

  std::vector<std::string> sorted;
  sorted.reserve(order_.size());
  while (!ready.empty()) {
    std::string current = ready.front();
    ready.erase(ready.begin());
    sorted.push_back(current);
    for (const auto& dependent : dependents[current]) {
      if (--indegree[dependent] == 0) {
        ready.push_back(dependent);
      }
    }
  }

  if (sorted.size() != order_.size()) {
    return core::fail(core::ErrorCode::FailedPrecondition, "plugin dependency cycle detected");
  }
  return sorted;
}

core::Status PluginManager::initialize_all() {
  if (initialized_) {
    return {};
  }
  auto ordered = resolve_order();
  if (!ordered) {
    return std::unexpected(ordered.error());
  }
  PluginContext ctx{&tools_, bus_, config_};
  for (const auto& id : *ordered) {
    auto& loaded = plugins_.at(id);
    const auto before = snapshot_tool_ids(tools_);
    const auto status = loaded.plugin->initialize(ctx);
    if (!status) {
      return core::fail(status.error().code(),
                        "plugin '" + id + "' failed to initialize: " + status.error().message());
    }
    for (const auto& tool_id : snapshot_tool_ids(tools_)) {
      if (!before.contains(tool_id)) {
        loaded.tool_ids.push_back(tool_id);
      }
    }
  }
  initialized_ = true;
  return {};
}

core::Status PluginManager::shutdown_all() {
  if (!initialized_) {
    return {};
  }
  for (auto it = order_.rbegin(); it != order_.rend(); ++it) {
    auto found = plugins_.find(*it);
    if (found == plugins_.end()) {
      continue;
    }
    const auto status = found->second.plugin->shutdown();
    if (!status) {
      core::Log::logger()->warn("plugin '{}' failed to shut down: {}", *it,
                                status.error().message());
    }
    // Retire the plugin's tools while its library is still resident: a tool
    // object's destructor lives in the plugin image and must not run after
    // dlclose.
    for (const auto& tool_id : found->second.tool_ids) {
      const auto removed = tools_.remove(tool_id);
      if (!removed) {
        core::Log::logger()->warn("failed to remove tool '{}' from plugin '{}'", tool_id, *it);
      }
    }
    found->second.tool_ids.clear();
  }

  // Release plugin instances, then unload their libraries.
  std::vector<LibraryHandle> handles;
  for (auto& [id, loaded] : plugins_) {
    if (loaded.handle != nullptr) {
      handles.push_back(loaded.handle);
    }
  }
  plugins_.clear();
  order_.clear();
  for (auto handle : handles) {
    close_library(handle);
  }
  initialized_ = false;
  return {};
}

std::vector<PluginMetadata> PluginManager::list() const {
  std::vector<PluginMetadata> metadata;
  metadata.reserve(plugins_.size());
  for (const auto& id : order_) {
    const auto found = plugins_.find(id);
    if (found != plugins_.end()) {
      metadata.push_back(found->second.plugin->metadata());
    }
  }
  std::sort(metadata.begin(), metadata.end(),
            [](const PluginMetadata& a, const PluginMetadata& b) { return a.id < b.id; });
  return metadata;
}

}  // namespace freecoder::plugin
