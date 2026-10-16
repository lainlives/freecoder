#include "freecoder/agent/context_window.hpp"
#include "freecoder/agent/message.hpp"
#include <numeric>

namespace freecoder::agent {

namespace {

[[nodiscard]] std::size_t tokens_for_msg(const Message& msg) {
  std::size_t t = 4; // Message overhead
  for (const auto& part : msg.contents()) {
    switch (part.kind) {
      case Part::Kind::Text:
      case Part::Kind::ToolCall:
      case Part::Kind::ToolResult:
        t += static_cast<std::size_t>(part.text().size() / 4.0 + 1);
        break;
      default:
        t += 100; // Media placeholders
    }
  }
  return t;
}

[[nodiscard]] std::vector<Message> by_oldest(std::vector<Message> m) {
  std::sort(m.begin(), m.end(), [](const auto& a, const auto& b){ return a.id() < b.id(); });
  return m;
}

} // namespace

std::size_t estimate_tokens(const std::vector<Message>& messages) {
  std::size_t total = 0;
  for (const auto& msg : messages) {
    total += tokens_for_msg(msg);
  }
  return total;
}

std::vector<Message> truncate_to_budget(
    std::vector<Message> messages,
    std::size_t max_tokens,
    ContextWindowTruncation strategy) {

  // Already fits - preserve order
  if (estimate_tokens(messages) <= max_tokens) {
    return by_oldest(std::move(messages));
  }

  auto sorted = by_oldest(std::move(messages));
  std::vector<Message> result;

  switch (strategy) {
    case ContextWindowTruncation::truncate: {
      // Delete oldest first until budget fits (keeps newest history)
      std::size_t kept = 0;
      for (size_t i = 0; i < sorted.size(); ++i) {
        auto budget = std::accumulate(sorted.begin(), sorted.begin() + i + 1,
            static_cast<std::size_t>(0),
            [&](std::size_t s, const auto& msg) { return s + tokens_for_msg(msg); });
        if (budget <= max_tokens) {
          kept = i + 1;
        } else {
          continue; // Will be deleted
        }
      }
      result.insert(result.end(), sorted.begin() + size_t(1), sorted.end());
      break;
    }

    case ContextWindowTruncation::middle_out: {
      // Delete middle 50%, keep first 25% and last 50%
      std::size_t n = sorted.size();
      std::size_t keep_start = n > 4 ? n / 4 : 1;
      std::size_t keep_end = n > 3 ? n * 3 / 4 : n - 1;
      
      // Keep first keep_start
      result.insert(result.end(), sorted.begin(), sorted.begin() + keep_start);
      
      // Delete middle (from keep_start to keep_end)
      // Keep last n - keep_end (approximately 50% from end)
      result.insert(result.end(), sorted.begin() + keep_end, sorted.end());
      break;
    }

    case ContextWindowTruncation::balanced: {
      // Delete from start: first 25%, middle: delete everything, keep last 25%
      std::size_t n = sorted.size();
      std::size_t cut_start = n / 4;
      std::size_t cut_end = n - n / 4; // Keep last quarter
      
      // Keep only last quarter (delete first 75%)
      result.insert(result.end(), sorted.begin() + cut_start, sorted.end());
      break;
    }
  }

  // Restore original message order by sorting by message id
  std::sort(result.begin(), result.end(),
      [](const auto& a, const auto& b) { return a.id() < b.id(); });
  return result;
}

} // namespace freecoder::agent
