#pragma once

#include "ring_buffer_contract.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <variant>

namespace styx_test {

namespace rb = styx::ring_buffer;

class MpmcRingBuffer {
 public:
  [[nodiscard]] static std::expected<MpmcRingBuffer, rb::spec::InitError> create(const rb::spec::Config& cfg) {
    if (cfg.capacity == 0) return std::unexpected(rb::InitError::zeroCapacity);
    return MpmcRingBuffer(std::make_unique<Core>(cfg.capacity));
  }

  [[nodiscard]] rb::spec::Response step(const rb::spec::Op& op) {
    return std::visit([this](const auto& o) { return apply(o); }, op);
  }

  [[nodiscard]] rb::spec::Observable observe() const {
    const std::lock_guard<std::mutex> lock(core_->mu);
    return rb::spec::Observable{static_cast<std::uint64_t>(core_->items.size()), core_->capacity};
  }

  [[nodiscard]] bool check_invariants() const {
    const std::lock_guard<std::mutex> lock(core_->mu);
    return core_->capacity > 0 && core_->items.size() <= core_->capacity;
  }

 private:
  struct Core {
    explicit Core(std::uint64_t cap) : capacity(cap) {}
    std::uint64_t capacity;
    mutable std::mutex mu;
    std::deque<std::int64_t> items;
  };

  explicit MpmcRingBuffer(std::unique_ptr<Core> core) : core_(std::move(core)) {}

  rb::spec::Response apply(const rb::OpPush& o) {
    const std::lock_guard<std::mutex> lock(core_->mu);
    if (core_->items.size() >= core_->capacity) return std::unexpected(rb::RingBufferError::full);
    core_->items.push_back(o.value);
    return std::int64_t{0};
  }

  rb::spec::Response apply(const rb::OpPop&) {
#if defined(STYX_MPMC_RACE_DUP_POP)
    std::optional<std::int64_t> peeked;
    {
      const std::lock_guard<std::mutex> lock(core_->mu);
      if (core_->items.empty()) return std::unexpected(rb::RingBufferError::empty);
      peeked = core_->items.front();
    }
    std::this_thread::yield();
    {
      const std::lock_guard<std::mutex> lock(core_->mu);
      if (!core_->items.empty()) core_->items.pop_front();
    }
    return *peeked;
#else
    const std::lock_guard<std::mutex> lock(core_->mu);
    if (core_->items.empty()) return std::unexpected(rb::RingBufferError::empty);
    const std::int64_t v = core_->items.front();
    core_->items.pop_front();
    return v;
#endif
  }

  rb::spec::Response apply(const rb::OpClear&) {
    const std::lock_guard<std::mutex> lock(core_->mu);
    core_->items.clear();
    return std::int64_t{0};
  }

  std::unique_ptr<Core> core_;
};

static_assert(styx::ring_buffer::Implementation<MpmcRingBuffer>);

}
