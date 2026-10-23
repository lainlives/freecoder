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

#include "freecoder/agent/message.hpp"
#include "freecoder/agent/session.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::plugin {
namespace {

namespace fs = std::filesystem;

class BuiltinToolsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    (void)register_file_tools(registry_);
    (void)register_search_tools(registry_);
    (void)register_shell_tools(registry_);
    (void)register_todo_tools(registry_);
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

TEST_F(BuiltinToolsTest, GlobMatchesRecursively) {
  write_file("a.txt", "x");
  fs::create_directories(dir_ / "sub");
  std::ofstream(dir_ / "sub" / "b.txt") << "y";
  std::ofstream(dir_ / "sub" / "c.md") << "z";

  auto all = invoke("file.glob", {{"pattern", "*.txt"}, {"path", dir_.string()}});
  ASSERT_TRUE(all.has_value()) << all.error().message();
  EXPECT_EQ(all->output.at("count"), 2);

  auto nested = invoke("file.glob", {{"pattern", "sub/*.txt"}, {"path", dir_.string()}});
  ASSERT_TRUE(nested.has_value());
  EXPECT_EQ(nested->output.at("count"), 1);
  EXPECT_EQ(nested->output.at("matches").at(0), "sub/b.txt");
}

TEST_F(BuiltinToolsTest, GrepFindsMatchesAndFiltersByGlob) {
  write_file("a.txt", "hello world\nfoo\n");
  fs::create_directories(dir_ / "sub");
  std::ofstream(dir_ / "sub" / "b.txt") << "hello there\n";

  auto all = invoke("file.grep", {{"pattern", "hello"}, {"path", dir_.string()}});
  ASSERT_TRUE(all.has_value()) << all.error().message();
  EXPECT_EQ(all->output.at("count"), 2);

  auto filtered =
      invoke("file.grep", {{"pattern", "hello"}, {"path", dir_.string()}, {"glob", "b.txt"}});
  ASSERT_TRUE(filtered.has_value());
  EXPECT_EQ(filtered->output.at("count"), 1);
  EXPECT_EQ(filtered->output.at("matches").at(0).at("path"), "sub/b.txt");
  EXPECT_EQ(filtered->output.at("matches").at(0).at("text"), "hello there");
}

TEST_F(BuiltinToolsTest, GrepRejectsInvalidPattern) {
  auto result = invoke("file.grep", {{"pattern", "("}, {"path", dir_.string()}});
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::InvalidArgument);
}

TEST_F(BuiltinToolsTest, ShellRunCapturesOutputAndExitCode) {
  auto result = invoke("shell.run", {{"command", "echo hi"}});
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result->output.at("exit_code"), 0);
  EXPECT_EQ(result->output.at("output"), "hi\n");
  EXPECT_FALSE(result->output.at("timed_out").get<bool>());

  auto failing = invoke("shell.run", {{"command", "exit 3"}});
  ASSERT_TRUE(failing.has_value());
  EXPECT_EQ(failing->output.at("exit_code"), 3);
}

TEST_F(BuiltinToolsTest, ShellRunTimesOut) {
  auto result = invoke("shell.run", {{"command", "sleep 5"}, {"timeout_ms", 200}});
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_TRUE(result->output.at("timed_out").get<bool>());
}

TEST_F(BuiltinToolsTest, PatchAppliesUnifiedDiff) {
  write_file("p.txt", "alpha\nbeta\ngamma\n");
  const std::string patch =
      "--- a/p.txt\n+++ b/p.txt\n@@ -1,3 +1,3 @@\n alpha\n-beta\n+BETA\n gamma\n";
  auto result = invoke("file.patch", {{"patch", patch}, {"path", dir_.string()}});
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result->output.at("count"), 1);
  EXPECT_EQ(result->output.at("files").at(0).at("path"), "p.txt");
  EXPECT_EQ(result->output.at("files").at(0).at("added"), 1);
  EXPECT_EQ(read_file("p.txt"), "alpha\nBETA\ngamma\n");
}

TEST_F(BuiltinToolsTest, PatchReportsContextMismatch) {
  write_file("p.txt", "alpha\nZZZ\ngamma\n");
  const std::string patch =
      "--- a/p.txt\n+++ b/p.txt\n@@ -1,3 +1,3 @@\n alpha\n-beta\n+BETA\n gamma\n";
  auto result = invoke("file.patch", {{"patch", patch}, {"path", dir_.string()}});
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::FailedPrecondition);
}

TEST_F(BuiltinToolsTest, TodoWriteThenReadRoundTrip) {
  auto written = invoke(
      "todo.write",
      {{"todos", {{{"content", "first"}, {"status", "in_progress"}}, {{"content", "second"}}}}});
  ASSERT_TRUE(written.has_value()) << written.error().message();
  EXPECT_EQ(written->output.at("count"), 2);
  EXPECT_EQ(written->output.at("todos").at(0).at("status"), "in_progress");
  EXPECT_EQ(written->output.at("todos").at(1).at("priority"), "medium");

  auto read = invoke("todo.read", nlohmann::json::object());
  ASSERT_TRUE(read.has_value());
  EXPECT_EQ(read->output.at("count"), 2);
  EXPECT_EQ(read->output.at("todos").at(0).at("content"), "first");
}

TEST_F(BuiltinToolsTest, TodoWriteRejectsBadInput) {
  auto not_array = invoke("todo.write", {{"todos", "nope"}});
  ASSERT_FALSE(not_array.has_value());
  EXPECT_EQ(not_array.error().code(), core::ErrorCode::InvalidArgument);

  auto missing_content = invoke("todo.write", {{"todos", {{{"status", "pending"}}}}});
  ASSERT_FALSE(missing_content.has_value());
  EXPECT_EQ(missing_content.error().code(), core::ErrorCode::InvalidArgument);
}

TEST_F(BuiltinToolsTest, TodoWriteEmitsUpdatedEvent) {
  auto bus = core::EventBus::create();
  int events = 0;
  auto subscription = bus->subscribe("todo.updated", [&](const core::Event& event) {
    ++events;
    EXPECT_EQ(event.payload.at("count"), 1);
  });

  auto tool = registry_.find("todo.write");
  ASSERT_NE(tool, nullptr);
  ToolContext context;
  context.bus = bus;
  const nlohmann::json input = {{"todos", {{{"content", "x"}}}}};
  auto result = tool->invoke(input, context);
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(events, 1);
}

// --- Pinned context tools ----------------------------------------------------

/// A text message carrying an explicit id (sessions store ids; bare
/// `text_message` calls do not assign one).
[[nodiscard]] agent::Message id_message(agent::Role role, std::string text, std::string id) {
  auto message = agent::Message::text_message(role, std::move(text));
  message.id = std::move(id);
  return message;
}

/// Build a tool context exposing `store`/`session` to the pin tools.
[[nodiscard]] ToolContext pin_context(agent::SessionStore& store, const std::string& session) {
  ToolContext context;
  context.session = &store;
  context.session_id = &session;
  return context;
}

[[nodiscard]] core::Result<ToolResult> invoke_tool(ToolRegistry& registry, const std::string& id,
                                                   const nlohmann::json& input,
                                                   ToolContext& context) {
  auto tool = registry.find(id);
  if (tool == nullptr) {
    return core::fail(core::ErrorCode::NotFound, "no such tool: " + id);
  }
  return tool->invoke(input, context);
}

[[nodiscard]] std::string pinned_text(const nlohmann::json& entry) {
  return entry.at("parts").at(0).at("text").get<std::string>();
}

TEST(BuiltinPinTools, RequireSessionContext) {
  ToolRegistry registry;
  ASSERT_TRUE(register_pin_tools(registry).has_value());

  ToolContext bare;
  for (const char* id : {"pin.message", "unpin.message", "list.pinned", "clear.pinned"}) {
    auto result = invoke_tool(registry, id, nlohmann::json::object(), bare);
    ASSERT_FALSE(result.has_value()) << id;
    EXPECT_EQ(result.error().code(), core::ErrorCode::FailedPrecondition) << id;
  }
}

TEST(BuiltinPinTools, RePinningSameMessageDoesNotDuplicate) {
  auto store = agent::SessionStore::in_memory();
  auto session = store->create_session();
  ASSERT_TRUE(session.has_value());
  ASSERT_TRUE(store->append(*session, id_message(agent::Role::User, "first", "m1")));
  ASSERT_TRUE(store->append(*session, id_message(agent::Role::User, "second", "m2")));

  ToolRegistry registry;
  ASSERT_TRUE(register_pin_tools(registry).has_value());
  auto context = pin_context(*store, *session);

  auto first = invoke_tool(registry, "pin.message", nlohmann::json::object(), context);
  ASSERT_TRUE(first.has_value()) << first.error().message();
  EXPECT_EQ(first->output.at("count"), 1);

  auto second = invoke_tool(registry, "pin.message", nlohmann::json::object(), context);
  ASSERT_TRUE(second.has_value()) << second.error().message();
  EXPECT_EQ(second->output.at("count"), 1);

  auto metadata = store->metadata(*session);
  ASSERT_TRUE(metadata.has_value());
  ASSERT_EQ(metadata->at("pinned_messages").size(), 1U);
  EXPECT_EQ(pinned_text(metadata->at("pinned_messages").at(0)), "second");
  EXPECT_EQ(metadata->at("pinned_messages").at(0).at("id"), "m2");
}

TEST(BuiltinPinTools, UnpinByMessageIdAndIndex) {
  auto store = agent::SessionStore::in_memory();
  auto session = store->create_session();
  ASSERT_TRUE(session.has_value());
  ASSERT_TRUE(store->append(*session, id_message(agent::Role::User, "one", "m1")));
  ASSERT_TRUE(store->append(*session, id_message(agent::Role::User, "two", "m2")));

  ToolRegistry registry;
  ASSERT_TRUE(register_pin_tools(registry).has_value());
  auto context = pin_context(*store, *session);

  ASSERT_TRUE(invoke_tool(registry, "pin.message", {{"message_id", "m1"}}, context).has_value());
  ASSERT_TRUE(invoke_tool(registry, "pin.message", {{"message_id", "m2"}}, context).has_value());

  auto by_id = invoke_tool(registry, "unpin.message", {{"message_id", "m1"}}, context);
  ASSERT_TRUE(by_id.has_value()) << by_id.error().message();
  EXPECT_EQ(by_id->output.at("count"), 1);
  {
    auto metadata = store->metadata(*session);
    ASSERT_TRUE(metadata.has_value());
    EXPECT_EQ(pinned_text(metadata->at("pinned_messages").at(0)), "two");
  }

  auto by_index = invoke_tool(registry, "unpin.message", {{"index", 0}}, context);
  ASSERT_TRUE(by_index.has_value()) << by_index.error().message();
  EXPECT_EQ(by_index->output.at("count"), 0);

  auto missing = invoke_tool(registry, "unpin.message", {{"index", 0}}, context);
  ASSERT_FALSE(missing.has_value());
  EXPECT_EQ(missing.error().code(), core::ErrorCode::NotFound);

  auto bad_index = invoke_tool(registry, "unpin.message", {{"index", "x"}}, context);
  ASSERT_FALSE(bad_index.has_value());
  EXPECT_EQ(bad_index.error().code(), core::ErrorCode::InvalidArgument);

  auto no_selector = invoke_tool(registry, "unpin.message", nlohmann::json::object(), context);
  ASSERT_FALSE(no_selector.has_value());
  EXPECT_EQ(no_selector.error().code(), core::ErrorCode::InvalidArgument);
}

TEST(BuiltinPinTools, CapsAtFiveEvictingOldestAndClears) {
  auto store = agent::SessionStore::in_memory();
  auto session = store->create_session();
  ASSERT_TRUE(session.has_value());

  ToolRegistry registry;
  ASSERT_TRUE(register_pin_tools(registry).has_value());
  auto context = pin_context(*store, *session);

  for (int i = 0; i < 6; ++i) {
    auto pinned =
        invoke_tool(registry, "pin.message", {{"text", "note " + std::to_string(i)}}, context);
    ASSERT_TRUE(pinned.has_value()) << pinned.error().message();
  }

  auto listing = invoke_tool(registry, "list.pinned", nlohmann::json::object(), context);
  ASSERT_TRUE(listing.has_value()) << listing.error().message();
  EXPECT_EQ(listing->output.at("count"), 5);
  const auto& pinned = listing->output.at("pinned");
  ASSERT_EQ(pinned.size(), 5U);
  EXPECT_EQ(pinned_text(pinned.at(0)), "note 1");  // "note 0" was evicted.
  EXPECT_EQ(pinned_text(pinned.at(4)), "note 5");

  auto cleared = invoke_tool(registry, "clear.pinned", nlohmann::json::object(), context);
  ASSERT_TRUE(cleared.has_value()) << cleared.error().message();
  EXPECT_EQ(cleared->output.at("status"), "cleared");

  auto after = invoke_tool(registry, "list.pinned", nlohmann::json::object(), context);
  ASSERT_TRUE(after.has_value());
  EXPECT_EQ(after->output.at("count"), 0);
}

}  // namespace
}  // namespace freecoder::plugin
