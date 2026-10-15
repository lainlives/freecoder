#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/future.hpp"
#include "freecoder/core/scheduler.hpp"

namespace freecoder::core {
namespace {

using namespace std::chrono_literals;

// --- Cancellation ------------------------------------------------------------

TEST(Cancellation, DefaultTokenIsNotCancelled) {
  const CancellationToken token;
  EXPECT_FALSE(token.is_cancelled());
}

TEST(Cancellation, CancelIsIdempotentAndSticky) {
  CancellationSource source;
  auto token = source.token();
  EXPECT_FALSE(token.is_cancelled());
  source.cancel();
  source.cancel();
  EXPECT_TRUE(token.is_cancelled());
}

TEST(Cancellation, CopiesShareState) {
  CancellationSource source;
  auto token = source.token();
  auto copy = token;
  source.cancel();
  EXPECT_TRUE(token.is_cancelled());
  EXPECT_TRUE(copy.is_cancelled());
}

TEST(Cancellation, CallbacksFireOnCancel) {
  CancellationSource source;
  auto token = source.token();
  std::atomic<int> fired{0};
  auto handle = token.on_cancelled([&] { ++fired; });
  EXPECT_EQ(fired.load(), 0);
  source.cancel();
  EXPECT_EQ(fired.load(), 1);
}

TEST(Cancellation, CallbackRunsImmediatelyIfAlreadyCancelled) {
  auto token = CancellationToken::cancelled();
  std::atomic<int> fired{0};
  auto handle = token.on_cancelled([&] { ++fired; });
  EXPECT_EQ(fired.load(), 1);
}

TEST(Cancellation, DeregisteredCallbackDoesNotFire) {
  CancellationSource source;
  auto token = source.token();
  std::atomic<int> fired{0};
  {
    auto handle = token.on_cancelled([&] { ++fired; });
  }
  source.cancel();
  EXPECT_EQ(fired.load(), 0);
}

// --- Future / Promise --------------------------------------------------------

TEST(Future, ResolvesWithValue) {
  Promise<int> promise;
  auto future = promise.get_future();
  EXPECT_FALSE(future.ready());
  promise.set_value(42);
  EXPECT_TRUE(future.ready());
  auto result = future.get();
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(*result, 42);
}

TEST(Future, ResolvesWithError) {
  Promise<int> promise;
  auto future = promise.get_future();
  promise.set_error(make_error(ErrorCode::InvalidArgument, "bad"));
  auto result = future.get();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), ErrorCode::InvalidArgument);
}

TEST(Future, SecondSetIsIgnored) {
  Promise<int> promise;
  auto future = promise.get_future();
  promise.set_value(1);
  promise.set_value(2);
  EXPECT_EQ(future.get().value(), 1);
}

TEST(Future, GetForTimesOut) {
  Promise<int> promise;
  auto future = promise.get_future();
  auto result = future.get_for(10ms);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), ErrorCode::Timeout);
}

TEST(Future, CancelUnblocksWaiter) {
  Promise<int> promise;
  auto future = promise.get_future();
  future.cancel();
  auto result = future.get();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), ErrorCode::Cancelled);
}

TEST(Future, VoidSpecializationResolves) {
  Promise<void> promise;
  auto future = promise.get_future();
  promise.set_value();
  EXPECT_TRUE(future.get().has_value());
}

TEST(Future, WaitsForValueOnAnotherThread) {
  Promise<int> promise;
  auto future = promise.get_future();
  std::thread producer([&] {
    std::this_thread::sleep_for(5ms);
    promise.set_value(7);
  });
  auto result = future.get();
  producer.join();
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(*result, 7);
}

// --- Scheduler ---------------------------------------------------------------

TEST(Scheduler, SubmitReturnsResult) {
  Scheduler scheduler(2);
  auto future = scheduler.submit([] { return 21 * 2; });
  auto result = future.get();
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(*result, 42);
}

TEST(Scheduler, SubmitVoidTask) {
  Scheduler scheduler(1);
  std::atomic<bool> ran{false};
  auto future = scheduler.submit([&] { ran.store(true); });
  ASSERT_TRUE(future.get().has_value());
  EXPECT_TRUE(ran.load());
}

TEST(Scheduler, ExceptionBecomesError) {
  Scheduler scheduler(1);
  auto future = scheduler.submit([]() -> int { throw std::runtime_error("boom"); });
  auto result = future.get();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), ErrorCode::Internal);
}

TEST(Scheduler, PostRunsTask) {
  Scheduler scheduler(2);
  std::atomic<int> counter{0};
  constexpr int kTasks = 32;
  for (int i = 0; i < kTasks; ++i) {
    scheduler.post([&counter] { ++counter; });
  }
  scheduler.stop();  // drains queued work
  EXPECT_EQ(counter.load(), kTasks);
}

TEST(Scheduler, ReportsThreadCount) {
  Scheduler scheduler(3);
  EXPECT_EQ(scheduler.thread_count(), 3u);
}

}  // namespace
}  // namespace freecoder::core