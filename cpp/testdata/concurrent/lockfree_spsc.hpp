#pragma once

#include "spsc_queue_contract.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace styx_test {

namespace spec = styx::spsc_queue::spec;
using styx::spsc_queue::OpFront;
using styx::spsc_queue::OpPop;
using styx::spsc_queue::OpTryConsume;
using styx::spsc_queue::OpTryConsumeThrow;
using styx::spsc_queue::OpTryPop;
using styx::spsc_queue::OpTryPopThrow;
using styx::spsc_queue::OpTryPush;
using styx::spsc_queue::OpTryPushThrow;
using styx::spsc_queue::ReplyAccepted;
using styx::spsc_queue::ReplyItem;
using styx::spsc_queue::ReplyThrew;

class LockFreeSpsc {
 public:
  [[nodiscard]] static bool allows_op(std::size_t tid, std::size_t num_threads, const spec::Op& op) noexcept {
    if (num_threads < 2) return false;
    const bool is_producer = std::holds_alternative<OpTryPush>(op) || std::holds_alternative<OpTryPushThrow>(op);
    return is_producer ? tid == 0 : tid == 1;
  }

  [[nodiscard]] static std::expected<LockFreeSpsc, spec::InitError> create(const spec::Config& cfg) {
    const std::size_t cap = std::max<std::size_t>(cfg.capacity, 1);
    return LockFreeSpsc(std::make_unique<Core>(cap));
  }

  [[nodiscard]] spec::Response step(const spec::Op& op) {
    return std::visit([this](const auto& o) { return apply(o); }, op);
  }

  [[nodiscard]] spec::Observable observe() const {
    const std::size_t t = core_->tail.load(std::memory_order_acquire);
    const std::size_t h = core_->head.load(std::memory_order_acquire);
    const std::size_t sz = t >= h ? t - h : core_->ring_cap - h + t;
    return spec::Observable{static_cast<std::uint64_t>(sz), sz == 0, static_cast<std::uint64_t>(core_->cap)};
  }

  [[nodiscard]] bool check_invariants() const {
    const std::size_t t = core_->tail.load(std::memory_order_acquire);
    const std::size_t h = core_->head.load(std::memory_order_acquire);
    return t < core_->ring_cap && h < core_->ring_cap && core_->ring_cap == core_->cap + 1;
  }

 private:
  struct Core {
    explicit Core(std::size_t capacity)
        : cap(capacity),
          ring_cap(capacity + 1),
#if defined(STYX_RACE_PUBLISH_EARLY)
          slots(std::make_unique<std::atomic<std::int64_t>[]>(capacity + 1))
#else
          slots(capacity + 1, 0)
#endif
    {
#if defined(STYX_RACE_PUBLISH_EARLY)
      for (std::size_t i = 0; i < ring_cap; ++i) slots[i].store(0, std::memory_order_relaxed);
#endif
    }

    std::size_t cap;
    std::size_t ring_cap;
    alignas(64) std::atomic<std::size_t> head{0};
    alignas(64) std::atomic<std::size_t> tail{0};
#if defined(STYX_RACE_PUBLISH_EARLY)
    std::unique_ptr<std::atomic<std::int64_t>[]> slots;
#else
    std::vector<std::int64_t> slots;
#endif
  };

  explicit LockFreeSpsc(std::unique_ptr<Core> core) : core_(std::move(core)) {}

  [[nodiscard]] std::size_t next_idx(std::size_t idx) const noexcept {
    const std::size_t n = idx + 1;
    return n == core_->ring_cap ? 0 : n;
  }

  [[nodiscard]] bool is_full(std::size_t t, std::size_t h) const noexcept { return next_idx(t) == h; }

  spec::Response apply(const OpTryPush& o) {
    const std::size_t t = core_->tail.load(std::memory_order_relaxed);
#if defined(STYX_RACE_RELAXED)
    const std::size_t h = core_->head.load(std::memory_order_relaxed);
#else
    const std::size_t h = core_->head.load(std::memory_order_acquire);
#endif
    const std::size_t nt = next_idx(t);
    if (nt == h) return ReplyAccepted{false};
#if defined(STYX_RACE_PUBLISH_EARLY)
    core_->tail.store(nt, std::memory_order_seq_cst);
    std::this_thread::yield();
    core_->slots[t].store(o.value, std::memory_order_seq_cst);
#elif defined(STYX_RACE_RELAXED)
    core_->slots[t] = o.value;
    core_->tail.store(nt, std::memory_order_relaxed);
#else
    core_->slots[t] = o.value;
    core_->tail.store(nt, std::memory_order_release);
#endif
    return ReplyAccepted{true};
  }

  spec::Response apply(const OpTryPushThrow&) {
    const std::size_t t = core_->tail.load(std::memory_order_relaxed);
#if defined(STYX_RACE_RELAXED)
    const std::size_t h = core_->head.load(std::memory_order_relaxed);
#else
    const std::size_t h = core_->head.load(std::memory_order_acquire);
#endif
    if (is_full(t, h)) return ReplyAccepted{false};
    return ReplyThrew{};
  }

  spec::Response apply(const OpFront&) {
    const std::size_t h = core_->head.load(std::memory_order_relaxed);
#if defined(STYX_RACE_RELAXED)
    const std::size_t t = core_->tail.load(std::memory_order_relaxed);
#elif defined(STYX_RACE_PUBLISH_EARLY)
    const std::size_t t = core_->tail.load(std::memory_order_seq_cst);
#else
    const std::size_t t = core_->tail.load(std::memory_order_acquire);
#endif
    if (h == t) return ReplyItem{std::nullopt};
#if defined(STYX_RACE_PUBLISH_EARLY)
    return ReplyItem{core_->slots[h].load(std::memory_order_seq_cst)};
#else
    return ReplyItem{core_->slots[h]};
#endif
  }

  spec::Response apply(const OpPop&) {
    const std::size_t h = core_->head.load(std::memory_order_relaxed);
#if defined(STYX_RACE_RELAXED)
    const std::size_t t = core_->tail.load(std::memory_order_relaxed);
#elif defined(STYX_RACE_PUBLISH_EARLY)
    const std::size_t t = core_->tail.load(std::memory_order_seq_cst);
#else
    const std::size_t t = core_->tail.load(std::memory_order_acquire);
#endif
    if (h == t) return ReplyAccepted{false};
    const std::size_t nh = next_idx(h);
#if defined(STYX_RACE_RELAXED)
    core_->head.store(nh, std::memory_order_relaxed);
#else
    core_->head.store(nh, std::memory_order_release);
#endif
    return ReplyAccepted{true};
  }

  spec::Response apply(const OpTryPop&) {
    const std::size_t h = core_->head.load(std::memory_order_relaxed);
#if defined(STYX_RACE_RELAXED)
    const std::size_t t = core_->tail.load(std::memory_order_relaxed);
#elif defined(STYX_RACE_PUBLISH_EARLY)
    const std::size_t t = core_->tail.load(std::memory_order_seq_cst);
#else
    const std::size_t t = core_->tail.load(std::memory_order_acquire);
#endif
    if (h == t) return ReplyItem{std::nullopt};
#if defined(STYX_RACE_PUBLISH_EARLY)
    const std::int64_t v = core_->slots[h].load(std::memory_order_seq_cst);
    core_->head.store(next_idx(h), std::memory_order_seq_cst);
#elif defined(STYX_RACE_RELAXED)
    const std::int64_t v = core_->slots[h];
    core_->head.store(next_idx(h), std::memory_order_relaxed);
#else
    const std::int64_t v = core_->slots[h];
    core_->head.store(next_idx(h), std::memory_order_release);
#endif
    return ReplyItem{v};
  }

  spec::Response apply(const OpTryPopThrow&) {
    const std::size_t h = core_->head.load(std::memory_order_relaxed);
#if defined(STYX_RACE_RELAXED)
    const std::size_t t = core_->tail.load(std::memory_order_relaxed);
#else
    const std::size_t t = core_->tail.load(std::memory_order_acquire);
#endif
    if (h == t) return ReplyAccepted{false};
    return ReplyThrew{};
  }

  spec::Response apply(const OpTryConsume&) { return apply(OpTryPop{}); }

  spec::Response apply(const OpTryConsumeThrow&) { return apply(OpTryPopThrow{}); }

  std::unique_ptr<Core> core_;
};

static_assert(styx::spsc_queue::Implementation<LockFreeSpsc>);

}
