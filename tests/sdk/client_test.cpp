#include "freecoder/sdk/client.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace freecoder::sdk {
namespace {

namespace fs = std::filesystem;

TEST(SessionDb, DefaultPathLivesUnderDotFreecoder) {
  const fs::path path = default_session_db_path();
  EXPECT_EQ(path.filename().string(), "sessions.db");
  EXPECT_EQ(path.parent_path().filename().string(), ".freecoder");
}

TEST(SessionDb, ExplicitPathOverrideIsPersistent) {
  const fs::path path = fs::temp_directory_path() / "freecoder-sdk-test.sqlite";
  std::error_code ec;
  fs::remove(path, ec);

  auto created = Client::create(ClientOptions{.session_db = path, .load_plugins = false});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  auto client = std::move(*created);

  ASSERT_TRUE(client->ensure_session_store().has_value());
  ASSERT_NE(client->session_store(), nullptr);
  EXPECT_TRUE(client->session_store()->persistent());

  fs::remove(path, ec);
  fs::remove(path.string() + "-wal", ec);
  fs::remove(path.string() + "-shm", ec);
}

TEST(SessionDb, EphemeralOptionUsesInMemoryStore) {
  auto created = Client::create(ClientOptions{.persist_sessions = false, .load_plugins = false});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  auto client = std::move(*created);

  ASSERT_TRUE(client->ensure_session_store().has_value());
  ASSERT_NE(client->session_store(), nullptr);
  EXPECT_FALSE(client->session_store()->persistent());
}

}  // namespace
}  // namespace freecoder::sdk
