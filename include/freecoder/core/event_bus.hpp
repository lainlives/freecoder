#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

#include "freecoder/core/event.hpp"

namespace freecoder::core {

/// Handle returned from `EventBus::subscribe`. Unsubscribes on destruction.
class Subscription {
 public:
  Subscription() = default;
  Subscription(std::uint64_t id, std::weak_ptr<class EventBus> bus)
      : id_(id), bus_(std::move(bus)) {}

  Subscription(const Subscription&) = delete;
  Subscription& operator=(const Subscription&) = delete;
  Subscription(Subscription&& other) noexcept;
  Subscription& operator=(Subscription&& other) noexcept;
  ~Subscription();

  [[nodiscard]] std::uint64_t id() const noexcept { return id_; }

  /// Cancel the subscription immediately. Idempotent.
  void reset() noexcept;

 private:
  std::uint64_t id_{0};
  std::weak_ptr<EventBus> bus_{};
};

/// A thread-safe, topic-based publish/subscribe bus.
///
/// Subscribers may register an exact topic (e.g. `"session.updated"`) or a
/// wildcard prefix (`"session.*"`). Delivery is synchronous and happens on the
/// publisher's thread; handlers must therefore be fast or hand off to a worker.
class EventBus : public std::enable_shared_from_this<EventBus> {
 public:
  using Handler = std::function<void(const Event&)>;

  EventBus();
  ~EventBus();

  EventBus(const EventBus&) = delete;
  EventBus& operator=(const EventBus&) = delete;

  /// Create a new, independent bus.
  [[nodiscard]] static std::shared_ptr<EventBus> create();

  /// Subscribe to a topic pattern. Returns a RAII subscription handle.
  Subscription subscribe(std::string_view pattern, Handler handler);

  /// Publish an event to all matching subscribers. Assigns a sequence number
  /// and timestamp if the event does not already carry them.
  void publish(Event event);

  /// Number of active subscriptions.
  [[nodiscard]] std::size_t subscriber_count() const;

  /// Sequence number of the most recently published event.
  [[nodiscard]] std::int64_t last_sequence() const;

 private:
  friend class Subscription;

  /// Remove a subscription by id (called by `Subscription`).
  void unsubscribe(std::uint64_t id);

  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace freecoder::core
