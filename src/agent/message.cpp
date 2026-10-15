#include "freecoder/agent/message.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <random>
#include <utility>

namespace freecoder::agent {
namespace {

[[nodiscard]] std::int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

[[nodiscard]] std::string kind_to_string(Part::Kind kind) {
  switch (kind) {
    case Part::Kind::Text:
      return "text";
    case Part::Kind::ToolCall:
      return "tool_call";
    case Part::Kind::ToolResult:
      return "tool_result";
  }
  return "text";
}

[[nodiscard]] Part::Kind kind_from_string(std::string_view name) {
  if (name == "tool_call") {
    return Part::Kind::ToolCall;
  }
  if (name == "tool_result") {
    return Part::Kind::ToolResult;
  }
  return Part::Kind::Text;
}

}  // namespace

std::string_view to_string(Role role) noexcept {
  switch (role) {
    case Role::System:
      return "system";
    case Role::User:
      return "user";
    case Role::Assistant:
      return "assistant";
    case Role::Tool:
      return "tool";
  }
  return "user";
}

Role role_from_string(std::string_view name) {
  if (name == "system") {
    return Role::System;
  }
  if (name == "assistant") {
    return Role::Assistant;
  }
  if (name == "tool") {
    return Role::Tool;
  }
  return Role::User;
}

// --- Part --------------------------------------------------------------------

Part Part::make_text(std::string text) {
  Part part;
  part.kind = Kind::Text;
  part.text = std::move(text);
  return part;
}

Part Part::make_tool_call(std::string id, std::string name, nlohmann::json arguments) {
  Part part;
  part.kind = Kind::ToolCall;
  part.tool_call_id = std::move(id);
  part.tool_name = std::move(name);
  part.arguments = std::move(arguments);
  return part;
}

Part Part::make_tool_result(std::string call_id, std::string name, nlohmann::json result,
                            bool is_error) {
  Part part;
  part.kind = Kind::ToolResult;
  part.tool_call_id = std::move(call_id);
  part.tool_name = std::move(name);
  part.result = std::move(result);
  part.is_error = is_error;
  return part;
}

// --- Message -----------------------------------------------------------------

std::string Message::text() const {
  std::string combined;
  for (const auto& part : parts) {
    if (part.kind == Part::Kind::Text) {
      combined += part.text;
    }
  }
  return combined;
}

std::vector<ToolCall> Message::tool_calls() const {
  std::vector<ToolCall> calls;
  for (const auto& part : parts) {
    if (part.kind == Part::Kind::ToolCall) {
      calls.push_back(ToolCall{part.tool_call_id, part.tool_name, part.arguments});
    }
  }
  return calls;
}

bool Message::has_tool_calls() const {
  for (const auto& part : parts) {
    if (part.kind == Part::Kind::ToolCall) {
      return true;
    }
  }
  return false;
}

Message Message::text_message(Role role, std::string text) {
  Message message;
  message.role = role;
  message.parts.push_back(Part::make_text(std::move(text)));
  message.created_at_ms = now_ms();
  return message;
}

Message Message::assistant(std::vector<Part> parts, std::string model) {
  Message message;
  message.role = Role::Assistant;
  message.parts = std::move(parts);
  message.model = std::move(model);
  message.created_at_ms = now_ms();
  return message;
}

Message Message::tool_result(std::string call_id, std::string name, nlohmann::json result,
                             bool is_error) {
  Message message;
  message.role = Role::Tool;
  message.parts.push_back(
      Part::make_tool_result(std::move(call_id), std::move(name), std::move(result), is_error));
  message.created_at_ms = now_ms();
  return message;
}

// --- JSON --------------------------------------------------------------------

void to_json(nlohmann::json& json, const Part& part) {
  json = nlohmann::json::object();
  json["kind"] = kind_to_string(part.kind);
  switch (part.kind) {
    case Part::Kind::Text:
      json["text"] = part.text;
      break;
    case Part::Kind::ToolCall:
      json["id"] = part.tool_call_id;
      json["name"] = part.tool_name;
      json["arguments"] = part.arguments;
      break;
    case Part::Kind::ToolResult:
      json["id"] = part.tool_call_id;
      json["name"] = part.tool_name;
      json["result"] = part.result;
      json["is_error"] = part.is_error;
      break;
  }
}

void from_json(const nlohmann::json& json, Part& part) {
  part = Part{};
  part.kind = kind_from_string(json.value("kind", std::string("text")));
  switch (part.kind) {
    case Part::Kind::Text:
      part.text = json.value("text", std::string{});
      break;
    case Part::Kind::ToolCall:
      part.tool_call_id = json.value("id", std::string{});
      part.tool_name = json.value("name", std::string{});
      part.arguments = json.value("arguments", nlohmann::json::object());
      break;
    case Part::Kind::ToolResult:
      part.tool_call_id = json.value("id", std::string{});
      part.tool_name = json.value("name", std::string{});
      part.result = json.value("result", nlohmann::json::object());
      part.is_error = json.value("is_error", false);
      break;
  }
}

void to_json(nlohmann::json& json, const Message& message) {
  json = nlohmann::json::object();
  json["id"] = message.id;
  json["role"] = std::string(to_string(message.role));
  json["parts"] = message.parts;
  json["model"] = message.model;
  json["created_at_ms"] = message.created_at_ms;
}

void from_json(const nlohmann::json& json, Message& message) {
  message = Message{};
  message.id = json.value("id", std::string{});
  message.role = role_from_string(json.value("role", std::string("user")));
  message.parts = json.value("parts", std::vector<Part>{});
  message.model = json.value("model", std::string{});
  message.created_at_ms = json.value("created_at_ms", std::int64_t{0});
}

std::string make_id(std::string_view prefix) {
  static std::atomic<std::uint64_t> counter{0};
  // A per-process salt keeps ids unique across short-lived processes (e.g. a
  // CLI invocation) that start within the same clock second.
  static const std::uint32_t salt = static_cast<std::uint32_t>(std::random_device{}());
  const auto now = std::chrono::system_clock::now();
  const auto seconds =
      std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
  const std::uint64_t seq = counter.fetch_add(1, std::memory_order_relaxed);
  char buffer[80];
  std::snprintf(buffer, sizeof(buffer), "%.*s_%lld_%08x%06llu", static_cast<int>(prefix.size()),
                prefix.data(), static_cast<long long>(seconds), salt,
                static_cast<unsigned long long>(seq % 1000000ULL));
  return std::string(buffer);
}

}  // namespace freecoder::agent