#include "freecoder/plugin/registry.hpp"

#include <algorithm>
#include <mutex>
#include <utility>

namespace freecoder::plugin {

core::Status ToolRegistry::add(std::shared_ptr<ITool> tool) {
  if (!tool) {
    return core::fail(core::ErrorCode::InvalidArgument, "cannot register a null tool");
  }
  const std::string id = tool->descriptor().id;
  if (id.empty()) {
    return core::fail(core::ErrorCode::InvalidArgument, "tool descriptor id must not be empty");
  }
  std::lock_guard lock(mutex_);
  auto insertion = tools_.emplace(id, std::move(tool));
  if (!insertion.second) {
    return core::fail(core::ErrorCode::AlreadyExists, "tool already registered: " + id);
  }
  return {};
}

core::Status ToolRegistry::remove(std::string_view id) {
  std::lock_guard lock(mutex_);
  const auto erased = tools_.erase(std::string(id));
  if (erased == 0) {
    return core::fail(core::ErrorCode::NotFound, "tool not found: " + std::string(id));
  }
  return {};
}

std::shared_ptr<ITool> ToolRegistry::find(std::string_view id) const {
  std::lock_guard lock(mutex_);
  const auto it = tools_.find(std::string(id));
  return it == tools_.end() ? nullptr : it->second;
}

bool ToolRegistry::contains(std::string_view id) const {
  std::lock_guard lock(mutex_);
  return tools_.find(std::string(id)) != tools_.end();
}

std::vector<ToolDescriptor> ToolRegistry::list() const {
  std::lock_guard lock(mutex_);
  std::vector<ToolDescriptor> descriptors;
  descriptors.reserve(tools_.size());
  for (const auto& [id, tool] : tools_) {
    descriptors.push_back(tool->descriptor());
  }
  std::sort(descriptors.begin(), descriptors.end(),
            [](const ToolDescriptor& a, const ToolDescriptor& b) { return a.id < b.id; });
  return descriptors;
}

std::size_t ToolRegistry::size() const {
  std::lock_guard lock(mutex_);
  return tools_.size();
}

}  // namespace freecoder::plugin
