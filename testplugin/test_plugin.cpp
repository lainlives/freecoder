#include <nlohmann/json.hpp>
#include <string>

#include "freecoder/plugin/sdk.hpp"

namespace {

struct TestPlugin : freecoder::plugin::PluginBase {
  [[nodiscard]] const freecoder::plugin::PluginMetadata& metadata() const noexcept override {
    static const freecoder::plugin::PluginMetadata meta{
        .id = "test.dev.testplugin",
        .name = "Test Plugin",
        .version = "1.0.0",
        .author = "freecoder",
        .description = "A test plugin for capability gating.",
        .dependencies = {},
    };
    return meta;
  }

  [[nodiscard]] freecoder::core::Status setup(freecoder::plugin::PluginContext& ctx) override {
    // No tools registered for this test
    return {};
  }
};

}

FRECODER_DEFINE_PLUGIN(TestPlugin, test_plugin)
