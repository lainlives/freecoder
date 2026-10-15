// Example dynamically loadable freecoder plugin.
//
// It registers a single `echo.reverse` tool and demonstrates the C ABI declared
// in <freecoder/plugin/abi.h>: the exported `freecoder_plugin_entry` symbol
// returns a descriptor table, and the opaque instance is an `IPlugin`.

#include <algorithm>
#include <nlohmann/json.hpp>
#include <string>

#include "freecoder/plugin/abi.h"
#include "freecoder/plugin/plugin.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"

namespace {

using freecoder::core::ErrorCode;
using freecoder::core::Result;
using freecoder::core::Status;
using freecoder::plugin::IPlugin;
using freecoder::plugin::PluginContext;
using freecoder::plugin::PluginMetadata;
using freecoder::plugin::ToolDescriptor;
using freecoder::plugin::ToolResult;

/// Reverses the `text` field of its input object.
Result<ToolResult> reverse_text(const nlohmann::json& input, freecoder::plugin::ToolContext&) {
  if (!input.is_object() || !input.contains("text") || !input.at("text").is_string()) {
    return freecoder::core::fail(ErrorCode::InvalidArgument,
                                 "expected an object with a string 'text'");
  }
  std::string text = input.at("text").get<std::string>();
  std::reverse(text.begin(), text.end());
  return ToolResult{.output = nlohmann::json{{"text", text}}};
}

class EchoPlugin final : public IPlugin {
 public:
  [[nodiscard]] const PluginMetadata& metadata() const noexcept override {
    static const PluginMetadata meta{
        .id = "dev.freecoder.echo",
        .name = "Echo",
        .version = "0.1.0",
        .author = "freecoder",
        .description = "Example dynamically loaded plugin providing echo tools.",
        .dependencies = {},
    };
    return meta;
  }

  [[nodiscard]] Status initialize(PluginContext& ctx) override {
    if (!ctx.valid()) {
      return freecoder::core::fail(ErrorCode::FailedPrecondition,
                                   "plugin context is not fully wired");
    }
    ToolDescriptor descriptor;
    descriptor.id = "echo.reverse";
    descriptor.name = "Reverse text";
    descriptor.description = "Returns the input text reversed.";
    descriptor.input_schema = {
        {"type", "object"},
        {"properties", {{"text", {{"type", "string"}}}}},
        {"required", nlohmann::json::array({"text"})},
    };
    descriptor.capabilities = {"pure"};
    return ctx.tools->add(freecoder::plugin::make_tool(std::move(descriptor), reverse_text));
  }

  [[nodiscard]] Status shutdown() override { return {}; }
};

}  // namespace

// The ABI entry points must have C language linkage *and* external linkage, so
// they deliberately live outside the anonymous namespace above.
extern "C" {

freecoder_plugin_instance* freecoder_echo_create() {
  return reinterpret_cast<freecoder_plugin_instance*>(new EchoPlugin());
}

void freecoder_echo_destroy(freecoder_plugin_instance* instance) {
  delete reinterpret_cast<EchoPlugin*>(instance);
}

const char* const kEchoDependencies[] = {nullptr};

const freecoder_plugin_metadata* freecoder_echo_metadata() {
  static const freecoder_plugin_metadata meta{
      FREECODER_PLUGIN_ABI_VERSION,
      "dev.freecoder.echo",
      "Echo",
      "0.1.0",
      "freecoder",
      "Example dynamically loaded plugin providing echo tools.",
      kEchoDependencies,
      0,
  };
  return &meta;
}

const freecoder_plugin_entrypoint kEchoEntry{
    FREECODER_PLUGIN_ABI_VERSION,
    freecoder_echo_create,
    freecoder_echo_destroy,
    freecoder_echo_metadata,
};

FREECODER_EXPORT const freecoder_plugin_entrypoint* freecoder_plugin_entry() {
  return &kEchoEntry;
}

}  // extern "C"
