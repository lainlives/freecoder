#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "freecoder/core/result.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::plugin {

/// Thread-safe registry of available tools, keyed by tool id.
///
/// The registry owns shared ownership of tools but is otherwise agnostic about
/// where they came from (built-in, statically linked, or dynamically loaded).
class ToolRegistry {
 public:
  ToolRegistry() = default;
  ~ToolRegistry() = default;

  ToolRegistry(const ToolRegistry&) = delete;
  ToolRegistry& operator=(const ToolRegistry&) = delete;

  /// Register a tool. Fails with `AlreadyExists` if the id is taken.
  core::Status add(std::shared_ptr<ITool> tool);

  /// Remove a tool by id. Fails with `NotFound` if absent.
  core::Status remove(std::string_view id);

  /// Look up a tool by id.
  [[nodiscard]] std::shared_ptr<ITool> find(std::string_view id) const;

  /// True if a tool with the given id is registered.
  [[nodiscard]] bool contains(std::string_view id) const;

  /// Snapshot of all descriptors, sorted by id.
  [[nodiscard]] std::vector<ToolDescriptor> list() const;

  [[nodiscard]] std::size_t size() const;

 private:
  mutable std::mutex mutex_;
  std::unordered_map<std::string, std::shared_ptr<ITool>> tools_;
};

}  // namespace freecoder::plugin
