#pragma once

#include "rare_contract.hpp"

#include <cstdint>
#include <expected>
#include <variant>

namespace styx_test {

class Rare {
 public:
  [[nodiscard]] static std::expected<Rare, std::monostate> create(const styx::rare::Config&) { return Rare{}; }

  [[nodiscard]] std::uint32_t step(const styx::rare::Op& op) {
    if (std::holds_alternative<styx::rare::OpFail>(op)) {
      ++fails_;
#ifdef RARE_STREAK_MUTANT
      if (fails_ == 16U) return 0;
#endif
      return fails_;
    }
    fails_ = 0;
    const auto* tap = std::get_if<styx::rare::OpTap>(&op);
    if (tap == nullptr) return 0;
#ifdef RARE_BOUNDARY_MUTANT
    if (tap->ms == 3000U) return 0;
#endif
    return tap->ms;
  }

  [[nodiscard]] std::monostate observe() const { return {}; }

 private:
  std::uint32_t fails_ = 0;
};

}
