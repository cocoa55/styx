#pragma once

#include "ring_buffer_contract.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <stdexcept>
#include <variant>

namespace styx::ring_buffer {

class RingBuffer {
 public:
  [[nodiscard]] static std::expected<RingBuffer, InitError> create(const Config& config) {
    if (config.capacity == 0) return std::unexpected(InitError::zeroCapacity);
    return RingBuffer(config.capacity);
  }

  [[nodiscard]] spec::Response step(const Op& op) {
    if (const auto* push = std::get_if<OpPush>(&op)) {
#ifdef STYX_M2_MUTANT
      if (items_.size() > capacity_) return std::unexpected(RingBufferError::full);
#else
      if (items_.size() >= capacity_) return std::unexpected(RingBufferError::full);
#endif
#ifdef STYX_M3_UB_MUTANT
      items_.push_back(push->value + 1 - 1);
#else
      items_.push_back(push->value);
#endif
      return 0;
    }
    if (std::holds_alternative<OpPop>(op)) {
      if (items_.empty()) return std::unexpected(RingBufferError::empty);
#ifdef STYX_M3_THROW_MUTANT
      if (items_.size() == 2) throw std::logic_error("mutant");
#endif
      const std::int64_t front = items_.front();
      items_.pop_front();
      return front;
    }
    items_.clear();
    return 0;
  }

  [[nodiscard]] Observable observe() const {
    return Observable{static_cast<std::uint64_t>(items_.size()), capacity_};
  }

 private:
  explicit RingBuffer(std::uint64_t capacity) : capacity_(capacity) {}

  std::deque<std::int64_t> items_;
  std::uint64_t capacity_;
};

static_assert(Implementation<RingBuffer>);

}
