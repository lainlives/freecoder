#include "freecoder/plugin/tool.hpp"

#include <utility>

#include "freecoder/core/event_bus.hpp"

namespace freecoder::plugin {

void ToolContext::emit(std::string topic, nlohmann::json payload) const {
  if (bus) {
    bus->publish(core::Event{std::move(topic), std::move(payload)});
  }
}

namespace {

/// Concrete tool backed by a `std::function`.
class FunctionTool final : public ITool {
 public:
  FunctionTool(ToolDescriptor descriptor, ToolFn fn)
      : descriptor_(std::move(descriptor)), fn_(std::move(fn)) {}

  [[nodiscard]] const ToolDescriptor& descriptor() const noexcept override { return descriptor_; }

  [[nodiscard]] core::Result<ToolResult> invoke(const nlohmann::json& input,
                                                ToolContext& ctx) override {
    if (!fn_) {
      return core::fail(core::ErrorCode::Internal,
                        "tool '" + descriptor_.id + "' has no implementation");
    }
    return fn_(input, ctx);
  }

 private:
  ToolDescriptor descriptor_;
  ToolFn fn_;
};

}  // namespace

std::shared_ptr<ITool> make_tool(ToolDescriptor descriptor, ToolFn fn) {
  return std::make_shared<FunctionTool>(std::move(descriptor), std::move(fn));
}

}  // namespace freecoder::plugin
