#include "freecoder/agent/session.hpp"

#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <string>

#include "freecoder/agent/message.hpp"
#include "freecoder/core/event.hpp"

namespace freecoder::agent {
namespace {

TEST(SessionStore, InMemoryCreateAndAppend) {
  auto store = SessionStore::in_memory();
  EXPECT_FALSE(store->persistent());

  auto session_id = store->create_session({{"title", "test"}});
  ASSERT_TRUE(session_id.has_value());
  EXPECT_TRUE(store->has_session(*session_id));

  auto message = Message::text_message(Role::User, "hello");
  message.id = make_id("msg");
  ASSERT_TRUE(store->append(*session_id, message).has_value());

  auto messages = store->messages(*session_id);
  ASSERT_TRUE(messages.has_value());
  ASSERT_EQ(messages->size(), 1U);
  EXPECT_EQ(messages->front().text(), "hello");
  EXPECT_EQ(messages->front().role, Role::User);
}

TEST(SessionStore, AppendToUnknownSessionFails) {
  auto store = SessionStore::in_memory();
  auto status = store->append("nope", Message::text_message(Role::User, "x"));
  ASSERT_FALSE(status.has_value());
  EXPECT_EQ(status.error().code(), core::ErrorCode::NotFound);
}

TEST(SessionStore, PreservesOrderAndRoles) {
  auto store = SessionStore::in_memory();
  auto session_id = store->create_session();
  ASSERT_TRUE(session_id.has_value());

  auto user = Message::text_message(Role::User, "q");
  user.id = make_id("msg");
  auto assistant = Message::assistant({Part::make_text("a")});
  assistant.id = make_id("msg");
  auto tool = Message::tool_result("call", "t", {{"ok", true}});
  tool.id = make_id("msg");

  ASSERT_TRUE(store->append(*session_id, user).has_value());
  ASSERT_TRUE(store->append(*session_id, assistant).has_value());
  ASSERT_TRUE(store->append(*session_id, tool).has_value());

  auto messages = store->messages(*session_id);
  ASSERT_TRUE(messages.has_value());
  ASSERT_EQ(messages->size(), 3U);
  EXPECT_EQ((*messages)[0].role, Role::User);
  EXPECT_EQ((*messages)[1].role, Role::Assistant);
  EXPECT_EQ((*messages)[2].role, Role::Tool);
  EXPECT_TRUE((*messages)[2].parts[0].result.at("ok").get<bool>());
}

TEST(SessionStore, EventsAppendAndReplay) {
  auto store = SessionStore::in_memory();
  auto session_id = store->create_session();
  ASSERT_TRUE(session_id.has_value());

  core::Event first{"agent.step", {{"step", 0}}};
  core::Event second{"agent.step", {{"step", 1}}};
  ASSERT_TRUE(store->append_event(*session_id, first).has_value());
  ASSERT_TRUE(store->append_event(*session_id, second).has_value());

  auto events = store->events(*session_id);
  ASSERT_TRUE(events.has_value());
  ASSERT_EQ(events->size(), 2U);
  EXPECT_EQ((*events)[0].topic, "agent.step");
  EXPECT_EQ((*events)[0].payload.at("step"), 0);
  EXPECT_EQ((*events)[1].payload.at("step"), 1);
}

TEST(SessionStore, MetadataRoundTrip) {
  auto store = SessionStore::in_memory();
  auto session_id = store->create_session({{"a", 1}});
  ASSERT_TRUE(session_id.has_value());

  ASSERT_TRUE(store->update_metadata(*session_id, {{"b", 2}}).has_value());
  auto meta = store->metadata(*session_id);
  ASSERT_TRUE(meta.has_value());
  EXPECT_EQ(meta->at("b"), 2);
}

TEST(SessionStore, MissingSessionIsNotFound) {
  auto store = SessionStore::in_memory();
  auto meta = store->metadata("ghost");
  ASSERT_FALSE(meta.has_value());
  EXPECT_EQ(meta.error().code(), core::ErrorCode::NotFound);
  EXPECT_FALSE(store->has_session("ghost"));
}

TEST(SessionStore, SQLitePersistsAcrossReopen) {
  namespace fs = std::filesystem;
  const fs::path path = fs::temp_directory_path() / ("freecoder-test-" + make_id("db") + ".sqlite");
  std::error_code ec;
  fs::remove(path, ec);

  std::string session_id;
  {
    auto store = SessionStore::open(path);
    if (!store.has_value()) {
      GTEST_SKIP() << "SQLite not available: " << store.error().message();
    }
    EXPECT_TRUE((*store)->persistent());
    auto created = (*store)->create_session({{"title", "persisted"}});
    ASSERT_TRUE(created.has_value());
    session_id = *created;

    auto message = Message::text_message(Role::User, "stored");
    message.id = make_id("msg");
    ASSERT_TRUE((*store)->append(session_id, message).has_value());
  }

  {
    auto store = SessionStore::open(path);
    ASSERT_TRUE(store.has_value());
    EXPECT_TRUE((*store)->has_session(session_id));
    auto messages = (*store)->messages(session_id);
    ASSERT_TRUE(messages.has_value());
    ASSERT_EQ(messages->size(), 1U);
    EXPECT_EQ(messages->front().text(), "stored");

    auto meta = (*store)->metadata(session_id);
    ASSERT_TRUE(meta.has_value());
    EXPECT_EQ(meta->at("title"), "persisted");
  }

  fs::remove(path, ec);
  fs::remove(path.string() + "-wal", ec);
  fs::remove(path.string() + "-shm", ec);
}

TEST(SessionStore, InMemoryListSessions) {
  auto store = SessionStore::in_memory();
  auto first = store->create_session({{"title", "first"}});
  auto second = store->create_session({{"title", "second"}});
  ASSERT_TRUE(first.has_value());
  ASSERT_TRUE(second.has_value());

  auto messages_first = store->messages(*first);
  ASSERT_TRUE(messages_first.has_value());
  auto msg = Message::text_message(Role::User, "hi");
  msg.id = make_id("msg");
  ASSERT_TRUE(store->append(*first, msg).has_value());

  auto sessions = store->list_sessions();
  ASSERT_TRUE(sessions.has_value());
  ASSERT_EQ(sessions->size(), 2U);

  // The session with a message has the most recent activity and sorts first.
  EXPECT_EQ(sessions->front().id, *first);
  EXPECT_EQ(sessions->front().message_count, 1U);
  EXPECT_TRUE(sessions->front().metadata.contains("title"));

  // An empty list is a valid result.
  auto empty = SessionStore::in_memory();
  auto none = empty->list_sessions();
  ASSERT_TRUE(none.has_value());
  EXPECT_TRUE(none->empty());
}

TEST(SessionStore, ListSessionsRespectsLimit) {
  auto store = SessionStore::in_memory();
  for (int i = 0; i < 3; ++i) {
    ASSERT_TRUE(store->create_session({{"n", i}}).has_value());
  }
  auto sessions = store->list_sessions(2);
  ASSERT_TRUE(sessions.has_value());
  EXPECT_EQ(sessions->size(), 2U);
}

TEST(SessionStore, SQLiteListSessions) {
  namespace fs = std::filesystem;
  const fs::path path = fs::temp_directory_path() / ("freecoder-test-" + make_id("db") + ".sqlite");
  std::error_code ec;
  fs::remove(path, ec);

  auto store = SessionStore::open(path);
  if (!store.has_value()) {
    GTEST_SKIP() << "SQLite not available: " << store.error().message();
  }
  auto created = (*store)->create_session({{"title", "listed"}});
  ASSERT_TRUE(created.has_value());
  auto msg = Message::text_message(Role::User, "hello");
  msg.id = make_id("msg");
  ASSERT_TRUE((*store)->append(*created, msg).has_value());

  auto sessions = (*store)->list_sessions();
  ASSERT_TRUE(sessions.has_value());
  ASSERT_EQ(sessions->size(), 1U);
  EXPECT_EQ(sessions->front().id, *created);
  EXPECT_EQ(sessions->front().message_count, 1U);
  EXPECT_EQ(sessions->front().metadata.at("title"), "listed");

  fs::remove(path, ec);
  fs::remove(path.string() + "-wal", ec);
  fs::remove(path.string() + "-shm", ec);
}

}  // namespace
}  // namespace freecoder::agent