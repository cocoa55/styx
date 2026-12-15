#pragma once

#include "ring_buffer_contract.hpp"
#include "styx_sched.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace styx_test {

namespace rb = styx::ring_buffer;

class PctRaceQueue {
 public:
  [[nodiscard]] static std::expected<PctRaceQueue, rb::spec::InitError> create(const rb::spec::Config& cfg) {
    if (cfg.capacity == 0) return std::unexpected(rb::InitError::zeroCapacity);
    return PctRaceQueue(std::make_unique<Core>(cfg.capacity));
  }

  [[nodiscard]] rb::spec::Response step(const rb::spec::Op& op) {
    return std::visit([this](const auto& o) { return apply(o); }, op);
  }

  [[nodiscard]] rb::spec::Observable observe() const {
    const std::lock_guard<std::mutex> lock(core_->mu);
    return rb::spec::Observable{static_cast<std::uint64_t>(core_->count), core_->capacity};
  }

  [[nodiscard]] bool check_invariants() const {
    const std::lock_guard<std::mutex> lock(core_->mu);
    return core_->capacity > 0 && core_->count <= core_->capacity && !core_->slots.empty() &&
           core_->count <= core_->slots.size() && core_->head < core_->slots.size() &&
           core_->tail < core_->slots.size() &&
           ((core_->head + core_->count) % core_->slots.size()) == core_->tail;
  }

 private:
  struct Core {
    static constexpr std::size_t kMaxInlineSlots = 4096U;
    explicit Core(std::uint64_t cap)
        : capacity(cap),
          slots(static_cast<std::size_t>(std::min<std::uint64_t>(cap, kMaxInlineSlots)), 0) {}
    std::uint64_t capacity;
    std::vector<std::int64_t> slots;
    std::size_t head = 0;
    std::size_t tail = 0;
    std::size_t count = 0;
    mutable std::mutex mu;
  };

  explicit PctRaceQueue(std::unique_ptr<Core> core) : core_(std::move(core)) {}

  rb::spec::Response apply(const rb::OpPush& o) {
    styx::sched::preempt_point();
    std::optional<rb::spec::Response> res;
    {
      const std::lock_guard<std::mutex> lock(core_->mu);
      if (core_->count >= core_->capacity) {
        res = std::unexpected(rb::RingBufferError::full);
      } else {
        if (core_->count == core_->slots.size()) {
          const std::size_t old_sz = core_->slots.size();
          const std::size_t new_sz = static_cast<std::size_t>(
              std::min<std::uint64_t>(core_->capacity, static_cast<std::uint64_t>(old_sz) * 2ULL));
          std::vector<std::int64_t> grown(new_sz, 0);
          for (std::size_t i = 0; i < core_->count; ++i) {
            grown[i] = core_->slots[(core_->head + i) % old_sz];
          }
          core_->slots = std::move(grown);
          core_->head = 0;
          core_->tail = core_->count;
        }
        core_->slots[core_->tail] = o.value;
        core_->tail = (core_->tail + 1U) % core_->slots.size();
        ++core_->count;
        res = std::int64_t{0};
      }
    }
    styx::sched::preempt_point();
    return *res;
  }

  rb::spec::Response apply(const rb::OpPop&) {
#if defined(STYX_PCT_RARE_RACE)
    for (;;) {
      std::size_t snap_head = 0;
      std::int64_t val = 0;
      {
        const std::lock_guard<std::mutex> lock(core_->mu);
        if (core_->count == 0) return std::unexpected(rb::RingBufferError::empty);
        snap_head = core_->head;
        val = core_->slots[snap_head];
      }
      styx::sched::preempt_point();
      {
        const std::lock_guard<std::mutex> lock(core_->mu);
        if (core_->head == snap_head && core_->count > 0) {
          core_->head = (core_->head + 1U) % core_->slots.size();
          --core_->count;
          return val;
        }
      }
    }
#else
    styx::sched::preempt_point();
    std::optional<rb::spec::Response> res;
    {
      const std::lock_guard<std::mutex> lock(core_->mu);
      if (core_->count == 0) {
        res = std::unexpected(rb::RingBufferError::empty);
      } else {
        const std::int64_t v = core_->slots[core_->head];
        core_->head = (core_->head + 1U) % core_->slots.size();
        --core_->count;
        res = v;
      }
    }
    styx::sched::preempt_point();
    return *res;
#endif
  }

  rb::spec::Response apply(const rb::OpClear&) {
    styx::sched::preempt_point();
    {
      const std::lock_guard<std::mutex> lock(core_->mu);
      core_->head = 0;
      core_->tail = 0;
      core_->count = 0;
    }
    styx::sched::preempt_point();
    return std::int64_t{0};
  }

  std::unique_ptr<Core> core_;
};

static_assert(styx::ring_buffer::Implementation<PctRaceQueue>);

}
