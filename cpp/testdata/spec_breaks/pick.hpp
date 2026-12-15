#pragma once

#include "pick_contract.hpp"

#include <cstdint>
#include <expected>
#include <variant>

namespace styx_test {

template <std::uint16_t Offset, std::uint16_t BadEvery>
class PickImpl {
 public:
  [[nodiscard]] static std::expected<PickImpl, std::monostate> create(const std::monostate&) { return PickImpl{}; }

  [[nodiscard]] std::uint16_t step(const styx::pick::Op& op) const {
    if (BadEvery != 0 && op.x % BadEvery == 0) return static_cast<std::uint16_t>(op.x + 2U);
    return static_cast<std::uint16_t>(op.x + Offset);
  }

  [[nodiscard]] std::monostate observe() const { return {}; }
};

using PickLow = PickImpl<0, 0>;
using PickHigh = PickImpl<1, 0>;
using PickBroken = PickImpl<1, 7>;

}
