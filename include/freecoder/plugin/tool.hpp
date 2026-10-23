#pragma once

#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::core {
class Config;
}  // namespace freecoder::core

namespace freecoder::agent {
class ModelProvider;
class SessionStore;
}  // namespace freecoder::agent

namespace freecoder::plugin {

class ToolRegistry;

/// Ambient services handed to a tool at invocation time.
///
/// The context is intentionally non-owning: the engine guarantees that the
/// referenced config and bus outlive any invocation.
struct ToolContext {
  const core::Config* config = nullptr;
  std::shared_ptr<core::EventBus> bus;
  core::CancellationToken cancellation{};

  /// Model and tool registry, provided when a tool needs to run a nested agent
  /// (e.g. `task`). Null when the tool is invoked outside an agent loop.
  agent::ModelProvider* model = nullptr;
  ToolRegistry* tools = nullptr;

  /// Session store and the active session id, provided when a tool needs to
  /// read or update session state (e.g. `pin.message`). Both are null when the
  /// tool is invoked outside a session.
  agent::SessionStore* session = nullptr;
  const std::string* session_id = nullptr;

  /// Cooperative cancellation check; long-running tools should poll this.
  [[nodiscard]] bool is_cancelled() const noexcept { return cancellation.is_cancelled(); }

  /// Publish an event on the ambient bus, if one is attached.
  void emit(std::string topic, nlohmann::json payload) const;
};

/// Static description of a tool, used for discovery and schema validation.
struct ToolDescriptor {
  std::string id;           ///< Stable unique id, e.g. "github.create_issue".
  std::string name;         ///< Human-readable display name.
  std::string description;  ///< One-paragraph description for the model.
  nlohmann::json input_schema = nlohmann::json::object();   ///< JSON Schema.
  nlohmann::json output_schema = nlohmann::json::object();  ///< Optional schema.
  std::vector<std::string> capabilities{};                  ///< Permission tags, e.g. "net".
};

/// Result payload returned by a tool invocation.
struct ToolResult {
  nlohmann::json output = nlohmann::json::object();
  bool truncated = false;

  [[nodiscard]] bool ok() const noexcept { return output.is_object(); }
};

/// The polymorphic tool interface implemented by plugins and built-ins.
class ITool {
 public:
  ITool() = default;
  virtual ~ITool() = default;

  ITool(const ITool&) = delete;
  ITool& operator=(const ITool&) = delete;

  [[nodiscard]] virtual const ToolDescriptor& descriptor() const noexcept = 0;

  /// Execute the tool. Implementations must not throw; return a `Result`.
  [[nodiscard]] virtual core::Result<ToolResult> invoke(const nlohmann::json& input,
                                                        ToolContext& ctx) = 0;
};

/// Callable signature for function-backed tools.
using ToolFn = std::function<core::Result<ToolResult>(const nlohmann::json&, ToolContext&)>;

/// Build a lightweight `ITool` from a descriptor and a callable.
[[nodiscard]] std::shared_ptr<ITool> make_tool(ToolDescriptor descriptor, ToolFn fn);

}  // namespace freecoder::plugin
