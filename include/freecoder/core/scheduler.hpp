#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "freecoder/core/future.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::core {

/// A fixed-size thread pool.
///
/// `submit()` runs a callable on a worker and returns a `Future` for its
/// result. `post()` enqueues a fire-and-forget task. Shutdown is graceful: the
/// queue is drained before workers exit.
class Scheduler {
 public:
  /// Construct and start a pool. `thread_count == 0` selects
  /// `std::thread::hardware_concurrency()` (falling back to 1).
  explicit Scheduler(std::size_t thread_count = 0);
  ~Scheduler();

  Scheduler(const Scheduler&) = delete;
  Scheduler& operator=(const Scheduler&) = delete;
  Scheduler(Scheduler&&) = delete;
  Scheduler& operator=(Scheduler&&) = delete;

  /// Start the workers. Idempotent; the constructor already calls this.
  void start();

  /// Stop the workers, draining queued tasks first. Idempotent.
  void stop();

  [[nodiscard]] bool running() const noexcept;
  [[nodiscard]] std::size_t thread_count() const noexcept;
  [[nodiscard]] std::size_t pending() const;

  /// Enqueue a fire-and-forget task.
  void post(std::move_only_function<void()> task);

  /// Enqueue `f`, returning a future for its return value. Exceptions thrown by
  /// `f` are converted into an `ErrorCode::Internal` error.
  template <class F>
  [[nodiscard]] auto submit(F&& f) -> Future<std::invoke_result_t<F>> {
    using R = std::invoke_result_t<F>;
    Promise<R> promise;
    Future<R> future = promise.get_future();
    CancellationToken token = promise.cancellation().token();
    post([promise = std::move(promise), fn = std::forward<F>(f), token]() mutable {
      if (token.is_cancelled()) {
        promise.set_error(Error{ErrorCode::Cancelled, "task cancelled before it started"});
        return;
      }
      try {
        if constexpr (std::is_void_v<R>) {
          fn();
          promise.set_value();
        } else {
          promise.set_value(fn());
        }
      } catch (const std::exception& e) {
        promise.set_error(Error{ErrorCode::Internal, e.what()});
      } catch (...) {
        promise.set_error(Error{ErrorCode::Internal, "task threw an unknown exception"});
      }
    });
    return future;
  }

 private:
  void worker_loop();

  std::size_t configured_threads_;
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::move_only_function<void()>> queue_;
  std::vector<std::thread> workers_;
  bool running_{false};
  bool stopping_{false};
};

}  // namespace freecoder::core