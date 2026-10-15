#pragma once

#include <memory>

namespace freecoder::core {
class Config;
class EventBus;
}  // namespace freecoder::core

namespace freecoder::plugin {

class ToolRegistry;

/// Services handed to a plugin during initialization and teardown.
///
/// Non-owning; the engine retains ownership of every referenced object and
/// guarantees they outlive the plugin's registered lifetime.
struct PluginContext {
  ToolRegistry* tools = nullptr;
  std::shared_ptr<core::EventBus> bus;
  const core::Config* config = nullptr;

  [[nodiscard]] bool valid() const noexcept { return tools != nullptr && bus != nullptr; }
};

}  // namespace freecoder::plugin
