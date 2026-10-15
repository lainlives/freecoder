#include "freecoder/core/event_bus.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <string>

namespace freecoder::core {
namespace {

TEST(EventBus, DeliversExactTopic) {
  auto bus = EventBus::create();
  int calls = 0;
  auto sub = bus->subscribe("session.updated", [&](const Event&) { ++calls; });

  bus->publish(Event{"session.updated", {{"id", "s1"}}});
  bus->publish(Event{"session.created", {}});

  EXPECT_EQ(calls, 1);
}

TEST(EventBus, WildcardMatchesDescendants) {
  auto bus = EventBus::create();
  int calls = 0;
  auto sub = bus->subscribe("session.*", [&](const Event&) { ++calls; });

  bus->publish(Event{"session", {}});
  bus->publish(Event{"session.updated", {}});
  bus->publish(Event{"session.message.part", {}});
  bus->publish(Event{"other.updated", {}});

  EXPECT_EQ(calls, 3);
}

TEST(EventBus, StarMatchesEverything) {
  auto bus = EventBus::create();
  int calls = 0;
  auto sub = bus->subscribe("*", [&](const Event&) { ++calls; });

  bus->publish(Event{"a", {}});
  bus->publish(Event{"b.c", {}});

  EXPECT_EQ(calls, 2);
}

TEST(EventBus, UnsubscribeOnDestructionStopsDelivery) {
  auto bus = EventBus::create();
  std::atomic<int> calls{0};
  {
    auto sub = bus->subscribe("tick", [&](const Event&) { ++calls; });
    bus->publish(Event{"tick", {}});
    EXPECT_EQ(calls.load(), 1);
  }
  bus->publish(Event{"tick", {}});
  EXPECT_EQ(calls.load(), 1);
  EXPECT_EQ(bus->subscriber_count(), 0U);
}

TEST(EventBus, AssignsMonotonicSequence) {
  auto bus = EventBus::create();
  bus->publish(Event{"a", {}});
  bus->publish(Event{"b", {}});
  EXPECT_EQ(bus->last_sequence(), 2);
}

TEST(EventBus, DeliveryDoesNotHoldLockDuringHandler) {
  auto bus = EventBus::create();
  Subscription inner;
  // A handler that subscribes must not deadlock.
  auto sub = bus->subscribe(
      "outer", [&](const Event&) { inner = bus->subscribe("inner", [](const Event&) {}); });
  bus->publish(Event{"outer", {}});
  EXPECT_GE(bus->subscriber_count(), 2U);
}

}  // namespace
}  // namespace freecoder::core
