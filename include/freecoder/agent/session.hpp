#pragma once

#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "freecoder/agent/message.hpp"
#include "freecoder/core/event.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::agent {

/// Persistent store for sessions, their messages, and their event log.
///
/// Backed by SQLite when available; otherwise falls back to an in-process,
/// non-persistent implementation (useful for tests and constrained builds).
class SessionStore {
 public:
  /// Open (creating if necessary) a SQLite-backed store at `path`.
  [[nodiscard]] static core::Result<std::unique_ptr<SessionStore>> open(
      const std::filesystem::path& path);

  /// Create a non-persistent, in-memory store.
  [[nodiscard]] static std::unique_ptr<SessionStore> in_memory();

  ~SessionStore();
  SessionStore(const SessionStore&) = delete;
  SessionStore& operator=(const SessionStore&) = delete;

  /// Create a new session and return its id.
  [[nodiscard]] core::Result<std::string> create_session(
      nlohmann::json metadata = nlohmann::json::object());

  /// True if the session exists.
  [[nodiscard]] bool has_session(const std::string& session_id) const;

  /// Append a message to a session.
  [[nodiscard]] core::Status append(const std::string& session_id, const Message& message);

  /// All messages of a session, in insertion order.
  [[nodiscard]] core::Result<std::vector<Message>> messages(const std::string& session_id) const;

  /// Number of messages in a session.
  [[nodiscard]] std::size_t message_count(const std::string& session_id) const;

  /// Append an event to the session's replay log.
  [[nodiscard]] core::Status append_event(const std::string& session_id, const core::Event& event);

  /// All events of a session, in sequence order.
  [[nodiscard]] core::Result<std::vector<core::Event>> events(const std::string& session_id) const;

  /// Replace a session's metadata document.
  [[nodiscard]] core::Status update_metadata(const std::string& session_id,
                                             nlohmann::json metadata);

  /// The session's metadata document.
  [[nodiscard]] core::Result<nlohmann::json> metadata(const std::string& session_id) const;

  /// True if the store persists to disk.
  [[nodiscard]] bool persistent() const noexcept;

 private:
  SessionStore();
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace freecoder::agent