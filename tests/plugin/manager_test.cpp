#include "freecoder/plugin/manager.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "freecoder/core/event_bus.hpp"
#include "freecoder/plugin/manifest.hpp"
#include "freecoder/plugin/registry.hpp"

namespace freecoder::plugin {
namespace {

namespace fs = std::filesystem;

int g_temp_counter = 0;

/// Build a manifest document, embedding an absolute library path so the plugin
/// module built by the test suite can be referenced from a scratch directory.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::string manifest_json(const std::string& id, const std::string& version,
                          const std::string& library,
                          const std::vector<std::pair<std::string, std::string>>& dependencies = {},
                          const std::vector<std::string>& capabilities = {}) {
  nlohmann::json doc;
  doc["id"] = id;
  doc["version"] = version;
  doc["library"] = library;
  if (!capabilities.empty()) {
    doc["capabilities"] = capabilities;
  }
  if (!dependencies.empty()) {
    nlohmann::json deps = nlohmann::json::array();
    for (const auto& [dep_id, constraint] : dependencies) {
      deps.push_back({{"id", dep_id}, {"version", constraint}});
    }
    doc["dependencies"] = deps;
  }
  return doc.dump();
}

class DiscoveryTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ =
        fs::temp_directory_path() / ("freecoder-plugin-test-" + std::to_string(++g_temp_counter));
    fs::create_directories(dir_);
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  void write(const std::string& name, const std::string& content) const {
    std::ofstream(dir_ / name) << content;
  }

  fs::path dir_;
};

TEST_F(DiscoveryTest, LoadsManifestDescribedPlugin) {
  write("filetools.freecoder.plugin", manifest_json("dev.freecoder.filetools", "0.1.0",
                                                    FREECODER_TEST_FILETOOLS_PLUGIN, {}, {"fs"}));

  ToolRegistry tools;
  auto bus = core::EventBus::create();
  PluginManager manager(tools, bus, nullptr);

  ASSERT_TRUE(manager.load_directory(dir_).has_value());
  ASSERT_TRUE(manager.initialize_all().has_value());

  EXPECT_EQ(manager.size(), 1U);
  EXPECT_TRUE(tools.contains("fs.read"));
  EXPECT_TRUE(tools.contains("fs.write"));
}

TEST_F(DiscoveryTest, ResolvesDependencyOrder) {
  // filetools depends on echo; both manifests are present and must load.
  write("echo.freecoder.plugin",
        manifest_json("dev.freecoder.echo", "0.1.0", FREECODER_TEST_ECHO_PLUGIN));
  write("filetools.freecoder.plugin",
        manifest_json("dev.freecoder.filetools", "0.1.0", FREECODER_TEST_FILETOOLS_PLUGIN,
                      {{"dev.freecoder.echo", ">=0.1.0"}}, {"fs"}));

  ToolRegistry tools;
  auto bus = core::EventBus::create();
  PluginManager manager(tools, bus, nullptr);

  ASSERT_TRUE(manager.load_directory(dir_).has_value());
  ASSERT_TRUE(manager.initialize_all().has_value());

  EXPECT_EQ(manager.size(), 2U);
  EXPECT_TRUE(tools.contains("echo.reverse"));
  EXPECT_TRUE(tools.contains("fs.read"));
}

TEST_F(DiscoveryTest, SkipsPluginWithUnsatisfiedDependencyVersion) {
  write("echo.freecoder.plugin",
        manifest_json("dev.freecoder.echo", "0.1.0", FREECODER_TEST_ECHO_PLUGIN));
  write("filetools.freecoder.plugin",
        manifest_json("dev.freecoder.filetools", "0.1.0", FREECODER_TEST_FILETOOLS_PLUGIN,
                      {{"dev.freecoder.echo", ">=9.0.0"}}, {"fs"}));

  ToolRegistry tools;
  auto bus = core::EventBus::create();
  PluginManager manager(tools, bus, nullptr);

  ASSERT_TRUE(manager.load_directory(dir_).has_value());
  ASSERT_TRUE(manager.initialize_all().has_value());

  EXPECT_EQ(manager.size(), 1U);
  EXPECT_TRUE(tools.contains("echo.reverse"));
  EXPECT_FALSE(tools.contains("fs.read"));
}

TEST_F(DiscoveryTest, SkipsPluginWithMissingDependency) {
  write("filetools.freecoder.plugin",
        manifest_json("dev.freecoder.filetools", "0.1.0", FREECODER_TEST_FILETOOLS_PLUGIN,
                      {{"dev.freecoder.absent", ">=0.1.0"}}, {"fs"}));

  ToolRegistry tools;
  auto bus = core::EventBus::create();
  PluginManager manager(tools, bus, nullptr);

  ASSERT_TRUE(manager.load_directory(dir_).has_value());
  EXPECT_EQ(manager.size(), 0U);
}

TEST_F(DiscoveryTest, EnforcesCapabilityPolicy) {
  write("filetools.freecoder.plugin", manifest_json("dev.freecoder.filetools", "0.1.0",
                                                    FREECODER_TEST_FILETOOLS_PLUGIN, {}, {"fs"}));

  ToolRegistry tools;
  auto bus = core::EventBus::create();
  PluginManager manager(tools, bus, nullptr);
  manager.set_allowed_capabilities({"net"});

  ASSERT_TRUE(manager.load_directory(dir_).has_value());
  EXPECT_EQ(manager.size(), 0U);

  // Permitting the declared capability lets the plugin load.
  manager.set_allowed_capabilities({"fs"});
  ASSERT_TRUE(manager.load_directory(dir_).has_value());
  EXPECT_EQ(manager.size(), 1U);
}

TEST_F(DiscoveryTest, SkipsManifestForMissingLibrary) {
  write("filetools.freecoder.plugin", manifest_json("dev.freecoder.filetools", "0.1.0",
                                                    (dir_ / "missing.so").string(), {}, {"fs"}));

  ToolRegistry tools;
  auto bus = core::EventBus::create();
  PluginManager manager(tools, bus, nullptr);

  ASSERT_TRUE(manager.load_directory(dir_).has_value());
  EXPECT_EQ(manager.size(), 0U);
}

TEST_F(DiscoveryTest, LoadsBareLibraryWithoutManifest) {
  const fs::path library = dir_ / fs::path(FREECODER_TEST_ECHO_PLUGIN).filename();
  fs::copy_file(FREECODER_TEST_ECHO_PLUGIN, library, fs::copy_options::overwrite_existing);

  ToolRegistry tools;
  auto bus = core::EventBus::create();
  PluginManager manager(tools, bus, nullptr);

  ASSERT_TRUE(manager.load_directory(dir_).has_value());
  ASSERT_TRUE(manager.initialize_all().has_value());

  EXPECT_EQ(manager.size(), 1U);
  EXPECT_TRUE(tools.contains("echo.reverse"));
}

TEST_F(DiscoveryTest, MissingDirectoryIsNotFound) {
  ToolRegistry tools;
  auto bus = core::EventBus::create();
  PluginManager manager(tools, bus, nullptr);

  auto status = manager.load_directory(dir_ / "does-not-exist");
  ASSERT_FALSE(status.has_value());
  EXPECT_EQ(status.error().code(), core::ErrorCode::NotFound);
}

}  // namespace
}  // namespace freecoder::plugin
