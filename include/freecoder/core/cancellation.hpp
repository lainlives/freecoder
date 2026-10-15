#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace freecoder::core {

namespace detail {

/// Shared cancellation state. Both a `CancellationSource` and every
/// `CancellationToken` derived from it point at the same state, so cancelling
/// through either runs the registered callbacks exactly once.
class CancellationState {
 public:
  using Callback = std::function<void()>;

  /// Set the flag and invoke (and clear) all registered callbacks.
  void cancel();

  [[nodiscard]] bool is_cancelled() const noexcept {
    return cancelled_.load(std::memory_order_acquire);
  }

  /// Register a callback. Returns a non-zero id. If already cancelled, the
  /// callback runs immediately and id 0 is returned.
  [[nodiscard]] std::size_t add_callback(Callback callback);

  /// Remove a callback by id.
  void remove_callback(std::size_t id);

 private:
  std::atomic<bool> cancelled_{false};
  std::mutex mutex_;
  std::vector<Callback> callbacks_;  // index 0 reserved
  std::atomic<std::size_t> next_id_{1};
};

}  // namespace detail

/// Cooperative cancellation token.
///
/// The token is thread-safe and cheap to copy. A cancelled token cannot be
/// un-cancelled. Consumers should poll `is_cancelled()` or register a callback
/// via `on_cancelled()`.
class CancellationToken {
 public:
  CancellationToken() : state_(std::make_shared<detail::CancellationState>()) {}

  explicit CancellationToken(std::shared_ptr<detail::CancellationState> state)
      : state_(std::move(state)) {}

  CancellationToken(const CancellationToken&) = default;
  CancellationToken& operator=(const CancellationToken&) = default;
  CancellationToken(CancellationToken&&) = default;
  CancellationToken& operator=(CancellationToken&&) = default;

  /// Create a token that is already cancelled.
  static CancellationToken cancelled() {
    auto token = CancellationToken();
    token.cancel();
    return token;
  }

  [[nodiscard]] bool is_cancelled() const noexcept { return state_ && state_->is_cancelled(); }

  /// Request cancellation. Idempotent. Invokes any registered callbacks.
  void cancel() noexcept { state_->cancel(); }

  [[nodiscard]] bool valid() const noexcept { return state_ != nullptr; }

  /// Handle returned from `on_cancelled`; deregisters the callback on
  /// destruction.
  class CallbackHandle {
   public:
    CallbackHandle() = default;
    CallbackHandle(std::shared_ptr<detail::CancellationState> state, std::size_t id)
        : id_(id), state_(std::move(state)) {}
    CallbackHandle(const CallbackHandle&) = delete;
    CallbackHandle& operator=(const CallbackHandle&) = delete;
    CallbackHandle(CallbackHandle&&) noexcept = default;
    CallbackHandle& operator=(CallbackHandle&&) noexcept = default;
    ~CallbackHandle() { reset(); }

    void reset() noexcept;

   private:
    std::size_t id_{0};
    std::shared_ptr<detail::CancellationState> state_;
  };

  /// Register a callback. If the token is already cancelled the callback runs
  /// immediately on the calling thread.
  [[nodiscard]] CallbackHandle on_cancelled(std::function<void()> callback);

 private:
  std::shared_ptr<detail::CancellationState> state_;
};

/// Owns cancellation state and hands out linked tokens.
class CancellationSource {
 public:
  CancellationSource() : state_(std::make_shared<detail::CancellationState>()) {}

  [[nodiscard]] CancellationToken token() const { return CancellationToken(state_); }

  void cancel() noexcept { state_->cancel(); }

  [[nodiscard]] bool is_cancelled() const noexcept { return state_->is_cancelled(); }

 private:
  std::shared_ptr<detail::CancellationState> state_;
};

}  // namespace freecoder::core