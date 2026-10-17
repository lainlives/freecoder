#include "freecoder/core/scheduler.hpp"

#include <algorithm>
#include <exception>
#include <utility>

#include "freecoder/core/log.hpp"

namespace freecoder::core {

Scheduler::Scheduler(std::size_t thread_count)
    : configured_threads_(thread_count != 0
                              ? thread_count
                              : std::max<std::size_t>(1, std::thread::hardware_concurrency())) {
  start();
}

Scheduler::~Scheduler() {
  stop();
}

void Scheduler::start() {
  std::lock_guard lock(mutex_);
  if (running_) {
    return;
  }
  stopping_ = false;
  running_ = true;
  workers_.reserve(configured_threads_);
  for (std::size_t i = 0; i < configured_threads_; ++i) {
    workers_.emplace_back([this] { worker_loop(); });
  }
}

void Scheduler::stop() {
  {
    std::lock_guard lock(mutex_);
    if (!running_) {
      return;
    }
    stopping_ = true;
  }
  cv_.notify_all();
  for (auto& worker : workers_) {
    if (worker.joinable()) {
      worker.join();
    }
  }
  std::lock_guard lock(mutex_);
  workers_.clear();
  running_ = false;
}

void Scheduler::worker_loop() {
  for (;;) {
    std::move_only_function<void()> task;
    {
      std::unique_lock lock(mutex_);
      cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
      if (queue_.empty()) {
        if (stopping_) {
          return;
        }
        continue;
      }
      task = std::move(queue_.front());
      queue_.pop_front();
    }
    try {
      task();
    } catch (const std::exception& e) {
      // Tasks are responsible for their own error handling; never let an
      // exception escape a worker thread.
      Log::logger()->error("scheduler task threw: {}", e.what());
    } catch (...) {
      Log::logger()->error("scheduler task threw an unknown exception");
    }
  }
}

bool Scheduler::running() const noexcept {
  std::lock_guard lock(mutex_);
  return running_;
}

std::size_t Scheduler::thread_count() const noexcept {
  return configured_threads_;
}

std::size_t Scheduler::pending() const {
  std::lock_guard lock(mutex_);
  return queue_.size();
}

void Scheduler::post(std::move_only_function<void()> task) {
  if (!task) {
    return;
  }
  {
    std::lock_guard lock(mutex_);
    if (!running_ || stopping_) {
      return;
    }
    queue_.push_back(std::move(task));
  }
  cv_.notify_one();
}

}  // namespace freecoder::core