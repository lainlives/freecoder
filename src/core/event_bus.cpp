#include "freecoder/core/event_bus.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace freecoder::core {
namespace {

/// Match a subscription pattern against a concrete topic.
///
/// Supported forms:
///   * `"*"`      — matches everything
///   * `"a.b.*"`  — matches `"a.b"` and any descendant (`"a.b.c"`, ...)
///   * `"a.b"`    — exact match only
[[nodiscard]] bool topic_matches(std::string_view pattern, std::string_view topic) {
  if (pattern == "*") {
    return true;
  }
  if (pattern.size() >= 2 && pattern.ends_with(".*")) {
    const std::string_view prefix = pattern.substr(0, pattern.size() - 2);
    return topic == prefix ||
           (topic.size() > prefix.size() && topic.compare(0, prefix.size(), prefix) == 0 &&
            topic[prefix.size()] == '.');
  }
  return pattern == topic;
}

}  // namespace

// --- Subscription ------------------------------------------------------------

Subscription::Subscription(Subscription&& other) noexcept
    : id_(other.id_), bus_(std::move(other.bus_)) {
  other.id_ = 0;
}

Subscription& Subscription::operator=(Subscription&& other) noexcept {
  if (this != &other) {
    reset();
    id_ = other.id_;
    bus_ = std::move(other.bus_);
    other.id_ = 0;
  }
  return *this;
}

Subscription::~Subscription() {
  reset();
}

void Subscription::reset() noexcept {
  if (id_ != 0) {
    if (auto bus = bus_.lock()) {
      bus->unsubscribe(id_);
    }
    id_ = 0;
    bus_.reset();
  }
}

// --- EventBus ----------------------------------------------------------------

struct EventBus::Impl {
  struct Entry {
    std::string pattern;
    Handler handler;
  };

  std::mutex mutex;
  std::unordered_map<std::uint64_t, Entry> entries;
  std::uint64_t next_id = 1;
  std::int64_t last_sequence = 0;
};

EventBus::EventBus() : impl_(std::make_unique<Impl>()) {}
EventBus::~EventBus() = default;

std::shared_ptr<EventBus> EventBus::create() {
  return std::make_shared<EventBus>();
}

Subscription EventBus::subscribe(std::string_view pattern, Handler handler) {
  std::lock_guard lock(impl_->mutex);
  const std::uint64_t id = impl_->next_id++;
  impl_->entries.emplace(id, Impl::Entry{std::string(pattern), std::move(handler)});
  return Subscription{id, weak_from_this()};
}

void EventBus::unsubscribe(std::uint64_t id) {
  std::lock_guard lock(impl_->mutex);
  impl_->entries.erase(id);
}

void EventBus::publish(Event event) {
  std::vector<Handler> handlers;
  {
    std::lock_guard lock(impl_->mutex);
    if (event.sequence == 0) {
      event.sequence = ++impl_->last_sequence;
    } else {
      impl_->last_sequence = std::max(impl_->last_sequence, event.sequence);
    }
    if (event.timestamp.time_since_epoch().count() == 0) {
      event.timestamp = std::chrono::system_clock::now();
    }
    handlers.reserve(impl_->entries.size());
    for (const auto& [id, entry] : impl_->entries) {
      if (topic_matches(entry.pattern, event.topic)) {
        handlers.push_back(entry.handler);
      }
    }
  }
  // Invoke outside the lock so handlers may subscribe/publish safely.
  for (const auto& handler : handlers) {
    if (handler) {
      handler(event);
    }
  }
}

std::size_t EventBus::subscriber_count() const {
  std::lock_guard lock(impl_->mutex);
  return impl_->entries.size();
}

std::int64_t EventBus::last_sequence() const {
  std::lock_guard lock(impl_->mutex);
  return impl_->last_sequence;
}

}  // namespace freecoder::core
