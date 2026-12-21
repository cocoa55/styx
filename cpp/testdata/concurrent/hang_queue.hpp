#pragma once

#include "ring_buffer_contract.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <variant>

namespace styx_test {

namespace rb = styx::ring_buffer;

inline void hang_pause() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
  __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(_M_ARM64)
  asm volatile("yield" ::: "memory");
#else
  std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

struct SpinLock {
  std::atomic<bool> locked{false};

  void lock() noexcept {
    while (locked.exchange(true, std::memory_order_acquire)) {
      while (locked.load(std::memory_order_relaxed)) {
        hang_pause();
      }
      std::this_thread::yield();
    }
  }

  void unlock() noexcept { locked.store(false, std::memory_order_release); }
};

class SpinGuard {
 public:
  explicit SpinGuard(SpinLock& lk) noexcept : lk_(lk) { lk_.lock(); }
  ~SpinGuard() noexcept { lk_.unlock(); }
  SpinGuard(const SpinGuard&) = delete;
  SpinGuard& operator=(const SpinGuard&) = delete;

 private:
  SpinLock& lk_;
};

class HangQueue {
 public:
  [[nodiscard]] static std::expected<HangQueue, rb::spec::InitError> create(const rb::spec::Config& cfg) {
    if (cfg.capacity == 0) return std::unexpected(rb::InitError::zeroCapacity);
    return HangQueue(std::make_unique<Core>(cfg.capacity));
  }

  [[nodiscard]] rb::spec::Response step(const rb::spec::Op& op) {
    return std::visit([this](const auto& o) { return apply(o); }, op);
  }

  [[nodiscard]] rb::spec::Observable observe() const {
#if defined(STYX_HANG_DEADLOCK_MUTANT)
    const SpinGuard lock(core_->spin_a);
#else
    const std::lock_guard<std::mutex> lock(core_->mu);
#endif
    return rb::spec::Observable{static_cast<std::uint64_t>(core_->items.size()), core_->capacity};
  }

  [[nodiscard]] bool check_invariants() const {
#if defined(STYX_HANG_DEADLOCK_MUTANT)
    const SpinGuard lock(core_->spin_a);
#else
    const std::lock_guard<std::mutex> lock(core_->mu);
#endif
    return core_->capacity > 0 && core_->items.size() <= core_->capacity;
  }

 private:
  struct Core {
    explicit Core(std::uint64_t cap) : capacity(cap) {}
    std::uint64_t capacity;
    mutable std::mutex mu;
    mutable SpinLock spin_a;
    mutable SpinLock spin_b;
    std::condition_variable cv_not_empty;
    std::condition_variable cv_not_full;
    std::deque<std::int64_t> items;
  };

  explicit HangQueue(std::unique_ptr<Core> core) : core_(std::move(core)) {}

  rb::spec::Response apply(const rb::OpPush& o) {
#if defined(STYX_HANG_DEADLOCK_MUTANT)
    const SpinGuard lock_a(core_->spin_a);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const SpinGuard lock_b(core_->spin_b);
    if (core_->items.size() >= core_->capacity) return std::unexpected(rb::RingBufferError::full);
    core_->items.push_back(o.value);
    return std::int64_t{0};
#elif defined(STYX_HANG_SLOW_PROGRESS_OK)
    const std::lock_guard<std::mutex> lock(core_->mu);
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    if (core_->items.size() >= core_->capacity) return std::unexpected(rb::RingBufferError::full);
    core_->items.push_back(o.value);
    return std::int64_t{0};
#elif defined(STYX_HANG_LIVELOCK_MUTANT)
    const std::lock_guard<std::mutex> lock(core_->mu);
    if (core_->items.size() >= core_->capacity) return std::unexpected(rb::RingBufferError::full);
    core_->items.push_back(o.value);
    return std::int64_t{0};
#elif defined(STYX_HANG_SHRINK_MUTANT)
    const auto bits = static_cast<std::uint64_t>(o.value);
    const bool wide = bits > 0xFFFFFFFFULL && bits != (std::uint64_t{1} << 63U);
    if (wide && (bits & 0xFFFFFFFFULL) == 0U) {
      for (;;) hang_pause();
    }
    const std::lock_guard<std::mutex> lock(core_->mu);
    if (core_->items.size() >= core_->capacity) return std::unexpected(rb::RingBufferError::full);
    core_->items.push_back(wide ? (o.value ^ 1) : o.value);
    return std::int64_t{0};
#else
    std::unique_lock<std::mutex> lock(core_->mu);
    if (core_->items.size() >= core_->capacity) {
      core_->cv_not_full.wait_for(lock, std::chrono::milliseconds(1),
                                  [this] { return core_->items.size() < core_->capacity; });
    }
    if (core_->items.size() >= core_->capacity) return std::unexpected(rb::RingBufferError::full);
    core_->items.push_back(o.value);
    core_->cv_not_empty.notify_one();
    return std::int64_t{0};
#endif
  }

  rb::spec::Response apply(const rb::OpPop&) {
#if defined(STYX_HANG_DEADLOCK_MUTANT)
    const SpinGuard lock_b(core_->spin_b);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const SpinGuard lock_a(core_->spin_a);
    if (core_->items.empty()) return std::unexpected(rb::RingBufferError::empty);
    const std::int64_t v = core_->items.front();
    core_->items.pop_front();
    return v;
#elif defined(STYX_HANG_SLOW_PROGRESS_OK)
    const std::lock_guard<std::mutex> lock(core_->mu);
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    if (core_->items.empty()) return std::unexpected(rb::RingBufferError::empty);
    const std::int64_t v = core_->items.front();
    core_->items.pop_front();
    return v;
#elif defined(STYX_HANG_LIVELOCK_MUTANT)
    std::unique_lock<std::mutex> lock(core_->mu);
    if (core_->items.empty()) {
      lock.unlock();
      for (;;) hang_pause();
    }
    const std::int64_t v = core_->items.front();
    core_->items.pop_front();
    return v;
#else
    std::unique_lock<std::mutex> lock(core_->mu);
    if (core_->items.empty()) {
      core_->cv_not_empty.wait_for(lock, std::chrono::milliseconds(1), [this] { return !core_->items.empty(); });
    }
    if (core_->items.empty()) return std::unexpected(rb::RingBufferError::empty);
    const std::int64_t v = core_->items.front();
    core_->items.pop_front();
    core_->cv_not_full.notify_one();
    return v;
#endif
  }

  rb::spec::Response apply(const rb::OpClear&) {
#if defined(STYX_HANG_DEADLOCK_MUTANT)
    const SpinGuard lock_a(core_->spin_a);
    const SpinGuard lock_b(core_->spin_b);
    core_->items.clear();
    return std::int64_t{0};
#elif defined(STYX_HANG_SLOW_PROGRESS_OK)
    const std::lock_guard<std::mutex> lock(core_->mu);
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    core_->items.clear();
    return std::int64_t{0};
#elif defined(STYX_HANG_LIVELOCK_MUTANT)
    const std::lock_guard<std::mutex> lock(core_->mu);
    core_->items.clear();
    return std::int64_t{0};
#else
    const std::lock_guard<std::mutex> lock(core_->mu);
    core_->items.clear();
    core_->cv_not_full.notify_all();
    return std::int64_t{0};
#endif
  }

  std::unique_ptr<Core> core_;
};

static_assert(styx::ring_buffer::Implementation<HangQueue>);

}
