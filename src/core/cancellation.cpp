#include "freecoder/core/cancellation.hpp"

#include <utility>

namespace freecoder::core {

namespace detail {

void CancellationState::cancel() {
  if (cancelled_.exchange(true, std::memory_order_acq_rel)) {
    return;  // already cancelled
  }

  // Snapshot and clear callbacks under the lock, then invoke them outside it so
  // a callback may safely re-enter the token.
  std::vector<Callback> pending;
  {
    std::lock_guard lock(mutex_);
    pending.swap(callbacks_);
  }
  for (auto& callback : pending) {
    if (callback) {
      callback();
    }
  }
}

std::size_t CancellationState::add_callback(Callback callback) {
  if (is_cancelled()) {
    callback();
    return 0;
  }

  std::lock_guard lock(mutex_);
  if (is_cancelled()) {  // re-check under the lock
    callback();
    return 0;
  }
  const std::size_t id = next_id_.fetch_add(1, std::memory_order_relaxed);
  if (callbacks_.empty()) {
    callbacks_.emplace_back(nullptr);  // reserve index 0
  }
  callbacks_.emplace_back(std::move(callback));
  return id;
}

void CancellationState::remove_callback(std::size_t id) {
  std::lock_guard lock(mutex_);
  if (id < callbacks_.size()) {
    callbacks_[id] = nullptr;
  }
}

}  // namespace detail

CancellationToken::CallbackHandle CancellationToken::on_cancelled(std::function<void()> callback) {
  const std::size_t id = state_->add_callback(std::move(callback));
  return CallbackHandle{state_, id};
}

void CancellationToken::CallbackHandle::reset() noexcept {
  if (id_ != 0 && state_) {
    state_->remove_callback(id_);
    id_ = 0;
  }
}

}  // namespace freecoder::core