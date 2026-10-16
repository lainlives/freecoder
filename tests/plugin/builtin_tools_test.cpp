#include "freecoder/plugin/builtin_tools.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>

#if !defined(_WIN32)
#include <unistd.h>
#endif

#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::plugin {
namespace {

namespace fs = std::filesystem;

class BuiltinToolsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    (void)register_file_tools(registry_);
    dir_ = fs::temp_directory_path() /
           ("freecoder-tools-" + std::to_string(::getpid()) + "-" + std::to_string(counter_++));
    fs::create_directories(dir_);
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  void write_file(const std::string& name, const std::string& content) const {
    std::ofstream(dir_ / name) << content;
  }

  [[nodiscard]] std::string read_file(const std::string& name) const {
    std::ifstream in(dir_ / name);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
  }

  core::Result<ToolResult> invoke(const std::string& id, const nlohmann::json& input) {
    auto tool = registry_.find(id);
    ToolContext context;
    return tool->invoke(input, context);
  }

  ToolRegistry registry_;
  fs::path dir_;
  static int counter_;
};

int BuiltinToolsTest::counter_ = 0;

TEST_F(BuiltinToolsTest, RegistersReadWriteEditList) {
  EXPECT_TRUE(registry_.contains("file.read"));
  EXPECT_TRUE(registry_.contains("file.write"));
  EXPECT_TRUE(registry_.contains("file.edit"));
  EXPECT_TRUE(registry_.contains("file.list"));
}

TEST_F(BuiltinToolsTest, WriteReportsDiffForNewFile) {
  const auto path = (dir_ / "new.txt").string();
  auto result = invoke("file.write", {{"path", path}, {"content", "hello\nworld\n"}});
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result->output.at("added"), 2);
  EXPECT_EQ(result->output.at("removed"), 0);
  EXPECT_NE(result->output.at("diff").get<std::string>().find("+hello"), std::string::npos);
  EXPECT_EQ(read_file("new.txt"), "hello\nworld\n");
}

TEST_F(BuiltinToolsTest, EditReplacesAndDiffs) {
  write_file("f.txt", "alpha\nbeta\ngamma\n");
  const auto path = (dir_ / "f.txt").string();
  auto result =
      invoke("file.edit", {{"path", path}, {"old_string", "beta"}, {"new_string", "BETA"}});
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result->output.at("replacements"), 1);
  EXPECT_EQ(result->output.at("added"), 1);
  EXPECT_EQ(result->output.at("removed"), 1);
  const std::string diff = result->output.at("diff").get<std::string>();
  EXPECT_NE(diff.find("-beta"), std::string::npos);
  EXPECT_NE(diff.find("+BETA"), std::string::npos);
  EXPECT_EQ(read_file("f.txt"), "alpha\nBETA\ngamma\n");
}

TEST_F(BuiltinToolsTest, EditFailsWhenStringMissing) {
  write_file("f.txt", "alpha\n");
  const auto path = (dir_ / "f.txt").string();
  auto result = invoke("file.edit", {{"path", path}, {"old_string", "zzz"}, {"new_string", "y"}});
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::NotFound);
}

TEST_F(BuiltinToolsTest, ReadReturnsContent) {
  write_file("f.txt", "content\n");
  const auto path = (dir_ / "f.txt").string();
  auto result = invoke("file.read", {{"path", path}});
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result->output.at("content"), "content\n");
}

TEST_F(BuiltinToolsTest, ReadMissingFileIsNotFound) {
  auto result = invoke("file.read", {{"path", (dir_ / "absent").string()}});
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::NotFound);
}

}  // namespace
}  // namespace freecoder::plugin
