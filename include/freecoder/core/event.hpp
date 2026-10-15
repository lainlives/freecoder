#pragma once

#include <chrono>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>

namespace freecoder::core {

/// A single published message on the event bus.
///
/// Events carry a topic (used for routing), an opaque JSON payload, and a
/// monotonically increasing sequence number assigned by the bus. This mirrors
/// the event-envelope shape used by the protocol layer so events can be
/// serialized for transport without translation.
struct Event {
  using json = nlohmann::json;

  std::string topic;
  json payload = json::object();
  std::int64_t sequence = 0;
  std::chrono::system_clock::time_point timestamp{};

  Event() = default;

  Event(std::string topic_, json payload_)
      : topic(std::move(topic_)), payload(std::move(payload_)) {}

  [[nodiscard]] bool empty() const noexcept { return topic.empty(); }
};

}  // namespace freecoder::core
