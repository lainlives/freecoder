#pragma once

#include <vector>
#include <string>
#include <nlohmann/json.hpp>
#include <algorithm>

#include "freecoder/agent/message.hpp"
#include "freecoder/core/log.hpp"

namespace freecoder::agent {

/// Context window truncation strategies for managing limited token budgets.
enum class ContextWindowTruncation {
  middle_out,   ///< Delete from middle 50%, keeping start + end
  truncate,     ///< Delete oldest first (FIFO, keeps most recent conversation)
  balanced,     ///< Delete 25% from start, 25% from middle (balanced)
};

constexpr std::string_view to_context_string(ContextWindowTruncation t) noexcept {
  switch (t) {
    case ContextWindowTruncation::middle_out: return "middle_out";
    case ContextWindowTruncation::truncate: return "truncate";
    case ContextWindowTruncation::balanced: return "balanced";
  }
  return "balanced";
}

/// Estimate tokens used by a message list.
///
/// @param messages Conversation history
/// @return Approximate token count (char/4 estimation with 4-token overhead per message)
[[nodiscard]] std::size_t estimate_tokens(const std::vector<Message>& messages);

/// Truncate messages to fit within token budget.
///
/// Each strategy deletes messages in a different order while trying to keep
/// important parts of the conversation:
/// - `truncate`: Keeps newest messages, deletes oldest (FIFO)
/// - `middle_out`: Keeps first quarter and last three-quarters, deletes middle
/// - `balanced`: Keeps first quarter and last three-quarters, deletes first half
///
/// @param messages Conversation to truncate (will be sorted by message id during)
/// @param max_tokens Maximum tokens to retain
/// @param strategy Which truncation strategy to use
/// @return Truncated message list in original order (by message id)
[[nodiscard]] std::vector<Message> truncate_to_budget(
    std::vector<Message> messages,
    std::size_t max_tokens,
    ContextWindowTruncation strategy = ContextWindowTruncation::balanced);

/// Add a pinned context marker to messages.
///
/// Pinned contexts should be re-injected during truncation so they survive.
/// Tools can use this to pin search results, document summaries, etc.
class PinnedContext;

[[nodiscard]] PinnedContext pin_context(const std::string& id, const std::string& text);  

}  // namespace freecoder::agent
