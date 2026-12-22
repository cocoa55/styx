#pragma once

#include "limit_contract.hpp"

#include <cstdint>
#include <expected>
#include <utility>
#include <variant>

namespace styx_test {

class Limit {
 public:
  [[nodiscard]] static std::expected<Limit, std::monostate> create(const styx::limit::Config&) { return Limit{}; }

  [[nodiscard]] bool step(const styx::limit::Op& op) {
    const std::uint32_t at = std::get<styx::limit::OpSeek>(op).at_;
#ifdef LIMIT_ZERO_MUTANT
    if (at == 0U) return false;
#endif
#ifdef LIMIT_FIRST_CALL_MUTANT
    static bool seen = false;
    if (at == 33554432U && !std::exchange(seen, true)) return false;
#endif
#ifdef LIMIT_INVARIANT_MUTANT
    broken_ = broken_ || at == 33554432U;
#endif
#ifdef LIMIT_CORRECT
    return at <= 33554432U;
#else
    return at < 33554432U;
#endif
  }

  [[nodiscard]] std::uint32_t observe() const { return 0; }

  [[nodiscard]] bool check_invariants() const { return !broken_; }

 private:
  bool broken_ = false;
};

}
