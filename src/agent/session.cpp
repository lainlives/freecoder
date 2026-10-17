#include "freecoder/agent/session.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "freecoder/core/log.hpp"

#if defined(FREECODER_HAVE_SQLITE)
#include <sqlite3.h>
#endif

namespace freecoder::agent {
namespace {

[[nodiscard]] std::int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

#if defined(FREECODER_HAVE_SQLITE)

core::Status exec(sqlite3* db, const char* sql) {
  char* error = nullptr;
  if (sqlite3_exec(db, sql, nullptr, nullptr, &error) != SQLITE_OK) {
    std::string message = error != nullptr ? error : "sqlite error";
    sqlite3_free(error);
    return core::fail(core::ErrorCode::Internal, message);
  }
  return {};
}

constexpr const char* kSchema = R"sql(
CREATE TABLE IF NOT EXISTS sessions (
  id           TEXT PRIMARY KEY,
  metadata     TEXT NOT NULL DEFAULT '{}',
  created_at_ms INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS messages (
  id           TEXT PRIMARY KEY,
  session_id   TEXT NOT NULL,
  seq          INTEGER NOT NULL,
  role         TEXT NOT NULL,
  data         TEXT NOT NULL,
  created_at_ms INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_messages_session ON messages(session_id, seq);
CREATE TABLE IF NOT EXISTS events (
  id           TEXT PRIMARY KEY,
  session_id   TEXT NOT NULL,
  seq          INTEGER NOT NULL,
  topic        TEXT NOT NULL,
  data         TEXT NOT NULL,
  created_at_ms INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_events_session ON events(session_id, seq);
)sql";

#endif  // FREECODER_HAVE_SQLITE

}  // namespace

struct SessionStore::Impl {
#if defined(FREECODER_HAVE_SQLITE)
  sqlite3* db = nullptr;
#endif
  bool persistent = false;
  mutable std::mutex mutex;

  // In-memory backend (used when SQLite is unavailable, or for in_memory()).
  std::unordered_map<std::string, nlohmann::json> mem_sessions;
  std::unordered_map<std::string, std::int64_t> mem_created;
  std::unordered_map<std::string, std::vector<Message>> mem_messages;
  std::unordered_map<std::string, std::vector<core::Event>> mem_events;
  std::unordered_map<std::string, std::int64_t> mem_msg_seq;
  std::unordered_map<std::string, std::int64_t> mem_evt_seq;

#if defined(FREECODER_HAVE_SQLITE)
  ~Impl() {
    if (db != nullptr) {
      sqlite3_close(db);
    }
  }
#endif
};

SessionStore::SessionStore() : impl_(std::make_unique<Impl>()) {}

SessionStore::~SessionStore() = default;

std::unique_ptr<SessionStore> SessionStore::in_memory() {
  auto store = std::unique_ptr<SessionStore>(new SessionStore());
  store->impl_->persistent = false;
  return store;
}

core::Result<std::unique_ptr<SessionStore>> SessionStore::open(const std::filesystem::path& path) {
#if defined(FREECODER_HAVE_SQLITE)
  auto store = std::unique_ptr<SessionStore>(new SessionStore());
  sqlite3* db = nullptr;
  const int rc = sqlite3_open(path.string().c_str(), &db);
  if (rc != SQLITE_OK) {
    std::string message = db != nullptr ? sqlite3_errmsg(db) : "cannot open db";
    if (db != nullptr) {
      sqlite3_close(db);
    }
    return core::fail(core::ErrorCode::Unavailable, "failed to open session store: " + message);
  }
  store->impl_->db = db;
  store->impl_->persistent = true;
  if (auto status = exec(db, kSchema); !status) {
    return std::unexpected(status.error());
  }
  if (auto status = exec(db, "PRAGMA journal_mode=WAL;"); !status) {
    return std::unexpected(status.error());
  }
  return store;
#else
  (void)path;
  return core::fail(core::ErrorCode::Unavailable, "freecoder was built without SQLite support");
#endif
}

bool SessionStore::persistent() const noexcept {
  return impl_->persistent;
}

core::Result<std::string> SessionStore::create_session(nlohmann::json metadata) {
  const std::string id = make_id("ses");
  const std::int64_t created = now_ms();
  std::lock_guard lock(impl_->mutex);

#if defined(FREECODER_HAVE_SQLITE)
  if (impl_->db != nullptr) {
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "INSERT INTO sessions (id, metadata, created_at_ms) VALUES (?, ?, ?);";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    const std::string meta_dump = metadata.dump();
    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, meta_dump.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, created);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    return id;
  }
#endif
  impl_->mem_sessions.emplace(id, std::move(metadata));
  impl_->mem_created.emplace(id, created);
  impl_->mem_messages.emplace(id, std::vector<Message>{});
  impl_->mem_events.emplace(id, std::vector<core::Event>{});
  return id;
}

bool SessionStore::has_session(const std::string& session_id) const {
  std::lock_guard lock(impl_->mutex);
#if defined(FREECODER_HAVE_SQLITE)
  if (impl_->db != nullptr) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(impl_->db, "SELECT 1 FROM sessions WHERE id = ?;", -1, &stmt, nullptr) !=
        SQLITE_OK) {
      return false;
    }
    sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
    const bool found = sqlite3_step(stmt) == SQLITE_ROW;
    sqlite3_finalize(stmt);
    return found;
  }
#endif
  return impl_->mem_sessions.contains(session_id);
}

core::Status SessionStore::append(const std::string& session_id, const Message& message) {
  std::lock_guard lock(impl_->mutex);

  // Stamp messages that arrive without a timestamp so ordering is meaningful.
  Message stored = message;
  if (stored.created_at_ms == 0) {
    stored.created_at_ms = now_ms();
  }

#if defined(FREECODER_HAVE_SQLITE)
  if (impl_->db != nullptr) {
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT INTO messages (id, session_id, seq, role, data, created_at_ms) "
        "VALUES (?, ?, (SELECT COALESCE(MAX(seq) + 1, 0) FROM messages WHERE "
        "session_id = ?), ?, ?, ?);";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    const std::string data = nlohmann::json(stored).dump();
    const std::string role(to_string(stored.role));
    sqlite3_bind_text(stmt, 1, stored.id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, session_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, session_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, role.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, data.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, stored.created_at_ms);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    return {};
  }
#endif
  auto it = impl_->mem_messages.find(session_id);
  if (it == impl_->mem_messages.end()) {
    return core::fail(core::ErrorCode::NotFound, "unknown session: " + session_id);
  }
  it->second.push_back(std::move(stored));
  impl_->mem_msg_seq[session_id] += 1;
  return {};
}

core::Result<std::vector<Message>> SessionStore::messages(const std::string& session_id) const {
  std::lock_guard lock(impl_->mutex);
#if defined(FREECODER_HAVE_SQLITE)
  if (impl_->db != nullptr) {
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "SELECT data FROM messages WHERE session_id = ? ORDER BY seq ASC;";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
    std::vector<Message> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
      const auto* text = sqlite3_column_text(stmt, 0);
      if (text == nullptr) {
        continue;
      }
      try {
        out.push_back(nlohmann::json::parse(reinterpret_cast<const char*>(text)).get<Message>());
      } catch (const nlohmann::json::exception& e) {
        sqlite3_finalize(stmt);
        return core::fail(core::ErrorCode::Internal,
                          std::string("corrupt message row: ") + e.what());
      }
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    return out;
  }
#endif
  auto it = impl_->mem_messages.find(session_id);
  if (it == impl_->mem_messages.end()) {
    return core::fail(core::ErrorCode::NotFound, "unknown session: " + session_id);
  }
  return it->second;
}

std::size_t SessionStore::message_count(const std::string& session_id) const {
  auto result = messages(session_id);
  return result ? result->size() : 0;
}

core::Result<std::vector<SessionInfo>> SessionStore::list_sessions(std::size_t limit) const {
  std::lock_guard lock(impl_->mutex);
  std::vector<SessionInfo> out;

#if defined(FREECODER_HAVE_SQLITE)
  if (impl_->db != nullptr) {
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT s.id, s.metadata, s.created_at_ms,"
        "       (SELECT COUNT(*) FROM messages m WHERE m.session_id = s.id) AS msg_count,"
        "       COALESCE((SELECT MAX(m.created_at_ms) FROM messages m WHERE m.session_id = s.id),"
        "                s.created_at_ms) AS updated"
        "  FROM sessions s"
        " ORDER BY updated DESC, msg_count DESC, s.created_at_ms DESC"
        " LIMIT ?;";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(limit));
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
      SessionInfo info;
      const auto* id = sqlite3_column_text(stmt, 0);
      const auto* meta = sqlite3_column_text(stmt, 1);
      info.id = id != nullptr ? reinterpret_cast<const char*>(id) : "";
      if (meta != nullptr) {
        try {
          info.metadata = nlohmann::json::parse(reinterpret_cast<const char*>(meta));
        } catch (const nlohmann::json::exception&) {
          info.metadata = nlohmann::json::object();
        }
      }
      info.created_at_ms = sqlite3_column_int64(stmt, 2);
      info.message_count = static_cast<std::size_t>(sqlite3_column_int64(stmt, 3));
      info.updated_at_ms = sqlite3_column_int64(stmt, 4);
      out.push_back(std::move(info));
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    return out;
  }
#endif

  for (const auto& [id, metadata] : impl_->mem_sessions) {
    SessionInfo info;
    info.id = id;
    info.metadata = metadata;
    if (auto created = impl_->mem_created.find(id); created != impl_->mem_created.end()) {
      info.created_at_ms = created->second;
    }
    info.updated_at_ms = info.created_at_ms;
    if (auto messages_it = impl_->mem_messages.find(id); messages_it != impl_->mem_messages.end()) {
      info.message_count = messages_it->second.size();
      for (const auto& message : messages_it->second) {
        info.updated_at_ms = std::max(info.updated_at_ms, message.created_at_ms);
      }
    }
    out.push_back(std::move(info));
  }
  std::sort(out.begin(), out.end(), [](const SessionInfo& a, const SessionInfo& b) {
    if (a.updated_at_ms != b.updated_at_ms) {
      return a.updated_at_ms > b.updated_at_ms;
    }
    if (a.message_count != b.message_count) {
      return a.message_count > b.message_count;
    }
    return a.created_at_ms > b.created_at_ms;
  });
  if (out.size() > limit) {
    out.resize(limit);
  }
  return out;
}

core::Status SessionStore::append_event(const std::string& session_id, const core::Event& event) {
  std::lock_guard lock(impl_->mutex);
#if defined(FREECODER_HAVE_SQLITE)
  if (impl_->db != nullptr) {
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT INTO events (id, session_id, seq, topic, data, created_at_ms) "
        "VALUES (?, ?, (SELECT COALESCE(MAX(seq) + 1, 0) FROM events WHERE "
        "session_id = ?), ?, ?, ?);";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    const std::string id = make_id("evt");
    const std::string data = event.payload.dump();
    const std::int64_t when =
        std::chrono::duration_cast<std::chrono::milliseconds>(event.timestamp.time_since_epoch())
            .count();
    sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, session_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, session_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, event.topic.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, data.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, when != 0 ? when : now_ms());
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    return {};
  }
#endif
  auto it = impl_->mem_events.find(session_id);
  if (it == impl_->mem_events.end()) {
    return core::fail(core::ErrorCode::NotFound, "unknown session: " + session_id);
  }
  core::Event stored = event;
  if (stored.timestamp.time_since_epoch().count() == 0) {
    stored.timestamp = std::chrono::system_clock::now();
  }
  stored.sequence = impl_->mem_evt_seq[session_id];
  impl_->mem_evt_seq[session_id] += 1;
  it->second.push_back(std::move(stored));
  return {};
}

core::Result<std::vector<core::Event>> SessionStore::events(const std::string& session_id) const {
  std::lock_guard lock(impl_->mutex);
#if defined(FREECODER_HAVE_SQLITE)
  if (impl_->db != nullptr) {
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT topic, data, seq, created_at_ms FROM events WHERE session_id = ? "
        "ORDER BY seq ASC;";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
    std::vector<core::Event> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
      core::Event event;
      const auto* topic = sqlite3_column_text(stmt, 0);
      const auto* data = sqlite3_column_text(stmt, 1);
      event.topic = topic != nullptr ? reinterpret_cast<const char*>(topic) : "";
      if (data != nullptr) {
        try {
          event.payload = nlohmann::json::parse(reinterpret_cast<const char*>(data));
        } catch (const nlohmann::json::exception&) {
          event.payload = nlohmann::json::object();
        }
      }
      event.sequence = sqlite3_column_int64(stmt, 2);
      const std::int64_t when = sqlite3_column_int64(stmt, 3);
      event.timestamp = std::chrono::system_clock::time_point(std::chrono::milliseconds(when));
      out.push_back(std::move(event));
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    return out;
  }
#endif
  auto it = impl_->mem_events.find(session_id);
  if (it == impl_->mem_events.end()) {
    return core::fail(core::ErrorCode::NotFound, "unknown session: " + session_id);
  }
  return it->second;
}

core::Status SessionStore::update_metadata(const std::string& session_id, nlohmann::json metadata) {
  std::lock_guard lock(impl_->mutex);
#if defined(FREECODER_HAVE_SQLITE)
  if (impl_->db != nullptr) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(impl_->db, "UPDATE sessions SET metadata = ? WHERE id = ?;", -1, &stmt,
                           nullptr) != SQLITE_OK) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    const std::string dump = metadata.dump();
    sqlite3_bind_text(stmt, 1, dump.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, session_id.c_str(), -1, SQLITE_TRANSIENT);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    return {};
  }
#endif
  auto it = impl_->mem_sessions.find(session_id);
  if (it == impl_->mem_sessions.end()) {
    return core::fail(core::ErrorCode::NotFound, "unknown session: " + session_id);
  }
  it->second = std::move(metadata);
  return {};
}

core::Result<nlohmann::json> SessionStore::metadata(const std::string& session_id) const {
  std::lock_guard lock(impl_->mutex);
#if defined(FREECODER_HAVE_SQLITE)
  if (impl_->db != nullptr) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(impl_->db, "SELECT metadata FROM sessions WHERE id = ?;", -1, &stmt,
                           nullptr) != SQLITE_OK) {
      return core::fail(core::ErrorCode::Internal, sqlite3_errmsg(impl_->db));
    }
    sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(stmt) != SQLITE_ROW) {
      sqlite3_finalize(stmt);
      return core::fail(core::ErrorCode::NotFound, "unknown session: " + session_id);
    }
    const auto* text = sqlite3_column_text(stmt, 0);
    nlohmann::json meta = nlohmann::json::object();
    if (text != nullptr) {
      try {
        meta = nlohmann::json::parse(reinterpret_cast<const char*>(text));
      } catch (const nlohmann::json::exception&) {
        meta = nlohmann::json::object();
      }
    }
    sqlite3_finalize(stmt);
    return meta;
  }
#endif
  auto it = impl_->mem_sessions.find(session_id);
  if (it == impl_->mem_sessions.end()) {
    return core::fail(core::ErrorCode::NotFound, "unknown session: " + session_id);
  }
  return it->second;
}

}  // namespace freecoder::agent