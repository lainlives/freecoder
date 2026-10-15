#pragma once

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace freecoder::agent {

/// Conversation role for a message.
enum class Role { System, User, Assistant, Tool };

[[nodiscard]] std::string_view to_string(Role role) noexcept;
[[nodiscard]] Role role_from_string(std::string_view name);

/// A tool invocation requested by the assistant.
struct ToolCall {
  std::string id;  ///< Provider-assigned call id.
  std::string name;
  nlohmann::json arguments = nlohmann::json::object();
};

/// A single unit of message content. A part is one of:
///   * `Text`       — model or user text
///   * `ToolCall`   — the assistant requesting a tool
///   * `ToolResult` — the result of executing a tool
struct Part {
  enum class Kind { Text, ToolCall, ToolResult };

  Kind kind = Kind::Text;

  std::string text;                                     ///< Kind::Text payload.
  std::string tool_call_id;                             ///< Kind::ToolCall/Result linkage.
  std::string tool_name;                                ///< Kind::ToolCall/Result name.
  nlohmann::json arguments = nlohmann::json::object();  ///< Kind::ToolCall.
  nlohmann::json result = nlohmann::json::object();     ///< Kind::ToolResult.
  bool is_error = false;                                ///< Kind::ToolResult.

  [[nodiscard]] static Part make_text(std::string text);
  [[nodiscard]] static Part make_tool_call(std::string id, std::string name,
                                           nlohmann::json arguments);
  [[nodiscard]] static Part make_tool_result(std::string call_id, std::string name,
                                             nlohmann::json result, bool is_error = false);
};

/// A message in a conversation.
struct Message {
  std::string id;
  Role role = Role::User;
  std::vector<Part> parts;
  std::string model;               ///< Producing model, for assistant messages.
  std::int64_t created_at_ms = 0;  ///< Unix epoch milliseconds.

  /// Concatenation of all `Text` parts.
  [[nodiscard]] std::string text() const;

  /// All `ToolCall` parts as structured calls.
  [[nodiscard]] std::vector<ToolCall> tool_calls() const;

  /// True if this message requests at least one tool call.
  [[nodiscard]] bool has_tool_calls() const;

  /// Construct a simple text message.
  [[nodiscard]] static Message text_message(Role role, std::string text);

  /// Construct an assistant message from a list of parts.
  [[nodiscard]] static Message assistant(std::vector<Part> parts, std::string model = {});

  /// Construct a tool-role message carrying a single tool result.
  [[nodiscard]] static Message tool_result(std::string call_id, std::string name,
                                           nlohmann::json result, bool is_error = false);
};

// JSON (de)serialization (part of the persisted session schema).
void to_json(nlohmann::json& json, const Part& part);
void from_json(const nlohmann::json& json, Part& part);
void to_json(nlohmann::json& json, const Message& message);
void from_json(const nlohmann::json& json, Message& message);

/// Generate a unique, time-sortable identifier with the given prefix, e.g.
/// `make_id("msg")` -> `"msg_20260101T120000_000123"`.
[[nodiscard]] std::string make_id(std::string_view prefix);

}  // namespace freecoder::agent