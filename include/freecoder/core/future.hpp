#pragma once

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::core {

template <class T>
class Future;

namespace detail {

template <class T>
struct SharedState {
  std::mutex mutex;
  std::condition_variable cv;
  std::optional<Result<T>> value;
  CancellationSource cancellation;
};

}  // namespace detail

/// The write end of a `Future`. Exactly one result may be set; subsequent
/// attempts are ignored.
template <class T>
class Promise {
 public:
  Promise() : state_(std::make_shared<detail::SharedState<T>>()) {}
  Promise(Promise&&) noexcept = default;
  Promise& operator=(Promise&&) noexcept = default;
  ~Promise() = default;

  Promise(const Promise&) = delete;
  Promise& operator=(const Promise&) = delete;

  /// Complete the promise with a value.
  void set_value(T value) {
    std::lock_guard lock(state_->mutex);
    if (state_->value) {
      return;
    }
    state_->value.emplace(std::move(value));
    state_->cv.notify_all();
  }

  /// Complete the promise with an error.
  void set_error(Error error) {
    std::lock_guard lock(state_->mutex);
    if (state_->value) {
      return;
    }
    state_->value = std::unexpected(std::move(error));
    state_->cv.notify_all();
  }

  /// The future bound to this promise. May be called once.
  [[nodiscard]] Future<T> get_future();

  /// Cancellation source associated with the future.
  [[nodiscard]] CancellationSource& cancellation() { return state_->cancellation; }

 private:
  std::shared_ptr<detail::SharedState<T>> state_;
};

/// The read end of a `Promise`. Blocking `get()` waits for completion; a
/// cancelled token unblocks waiters with `ErrorCode::Cancelled`.
template <class T>
class Future {
 public:
  Future() = default;

  [[nodiscard]] bool valid() const noexcept { return state_ != nullptr; }

  [[nodiscard]] bool ready() const {
    if (!state_) {
      return false;
    }
    std::lock_guard lock(state_->mutex);
    return state_->value.has_value();
  }

  /// Block until a value or error is available.
  [[nodiscard]] Result<T> get() {
    std::unique_lock lock(state_->mutex);
    state_->cv.wait(
        lock, [this] { return state_->value.has_value() || state_->cancellation.is_cancelled(); });
    if (state_->value) {
      return std::move(*state_->value);
    }
    return fail(ErrorCode::Cancelled, "future was cancelled");
  }

  /// Block up to `timeout`, returning `ErrorCode::Timeout` if it elapses.
  template <class Rep, class Period>
  [[nodiscard]] Result<T> get_for(const std::chrono::duration<Rep, Period>& timeout) {
    std::unique_lock lock(state_->mutex);
    const bool done = state_->cv.wait_for(lock, timeout, [this] {
      return state_->value.has_value() || state_->cancellation.is_cancelled();
    });
    if (!done) {
      return fail(ErrorCode::Timeout, "future timed out");
    }
    if (state_->value) {
      return std::move(*state_->value);
    }
    return fail(ErrorCode::Cancelled, "future was cancelled");
  }

  /// Block until a value or error is available (discarding the result).
  void wait() const {
    std::unique_lock lock(state_->mutex);
    state_->cv.wait(
        lock, [this] { return state_->value.has_value() || state_->cancellation.is_cancelled(); });
  }

  /// Request cancellation; waiters are released with `ErrorCode::Cancelled`.
  void cancel() {
    if (state_) {
      state_->cancellation.cancel();
      state_->cv.notify_all();
    }
  }

  [[nodiscard]] bool is_cancelled() const { return state_ && state_->cancellation.is_cancelled(); }

  [[nodiscard]] CancellationToken cancellation_token() const {
    return state_ ? state_->cancellation.token() : CancellationToken{};
  }

 private:
  friend class Promise<T>;
  explicit Future(std::shared_ptr<detail::SharedState<T>> state) : state_(std::move(state)) {}

  std::shared_ptr<detail::SharedState<T>> state_;
};

template <class T>
Future<T> Promise<T>::get_future() {
  return Future<T>{state_};
}

// --- void specialization ------------------------------------------------------

namespace detail {

template <>
struct SharedState<void> {
  std::mutex mutex;
  std::condition_variable cv;
  std::optional<Status> value;
  CancellationSource cancellation;
};

}  // namespace detail

template <>
class Promise<void> {
 public:
  Promise() : state_(std::make_shared<detail::SharedState<void>>()) {}
  Promise(Promise&&) noexcept = default;
  Promise& operator=(Promise&&) noexcept = default;
  ~Promise() = default;

  Promise(const Promise&) = delete;
  Promise& operator=(const Promise&) = delete;

  void set_value() {
    std::lock_guard lock(state_->mutex);
    if (state_->value) {
      return;
    }
    state_->value.emplace();
    state_->cv.notify_all();
  }

  void set_error(Error error) {
    std::lock_guard lock(state_->mutex);
    if (state_->value) {
      return;
    }
    state_->value = std::unexpected(std::move(error));
    state_->cv.notify_all();
  }

  [[nodiscard]] Future<void> get_future();

  [[nodiscard]] CancellationSource& cancellation() { return state_->cancellation; }

 private:
  std::shared_ptr<detail::SharedState<void>> state_;
};

template <>
class Future<void> {
 public:
  Future() = default;

  [[nodiscard]] bool valid() const noexcept { return state_ != nullptr; }

  [[nodiscard]] bool ready() const {
    if (!state_) {
      return false;
    }
    std::lock_guard lock(state_->mutex);
    return state_->value.has_value();
  }

  [[nodiscard]] Status get() {
    std::unique_lock lock(state_->mutex);
    state_->cv.wait(
        lock, [this] { return state_->value.has_value() || state_->cancellation.is_cancelled(); });
    if (state_->value) {
      return std::move(*state_->value);
    }
    return fail(ErrorCode::Cancelled, "future was cancelled");
  }

  template <class Rep, class Period>
  [[nodiscard]] Status get_for(const std::chrono::duration<Rep, Period>& timeout) {
    std::unique_lock lock(state_->mutex);
    const bool done = state_->cv.wait_for(lock, timeout, [this] {
      return state_->value.has_value() || state_->cancellation.is_cancelled();
    });
    if (!done) {
      return fail(ErrorCode::Timeout, "future timed out");
    }
    if (state_->value) {
      return std::move(*state_->value);
    }
    return fail(ErrorCode::Cancelled, "future was cancelled");
  }

  void wait() const {
    std::unique_lock lock(state_->mutex);
    state_->cv.wait(
        lock, [this] { return state_->value.has_value() || state_->cancellation.is_cancelled(); });
  }

  void cancel() {
    if (state_) {
      state_->cancellation.cancel();
      state_->cv.notify_all();
    }
  }

  [[nodiscard]] bool is_cancelled() const { return state_ && state_->cancellation.is_cancelled(); }

  [[nodiscard]] CancellationToken cancellation_token() const {
    return state_ ? state_->cancellation.token() : CancellationToken{};
  }

 private:
  friend class Promise<void>;
  explicit Future(std::shared_ptr<detail::SharedState<void>> state) : state_(std::move(state)) {}

  std::shared_ptr<detail::SharedState<void>> state_;
};

inline Future<void> Promise<void>::get_future() {
  return Future<void>{state_};
}

}  // namespace freecoder::core