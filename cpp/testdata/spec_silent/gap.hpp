#pragma once

#ifdef GAP_RELATIONAL
#include "gap_rel_contract.hpp"
namespace gap_spec = styx::gap_rel;
#else
#include "gap_contract.hpp"
namespace gap_spec = styx::gap;
#endif

#include <cstdint>
#include <cstdlib>
#include <expected>
#include <variant>

namespace styx_test {

class Gap {
 public:
  [[nodiscard]] static std::expected<Gap, std::monostate> create(const gap_spec::Config&) { return Gap{}; }

  [[nodiscard]] std::uint8_t step(const gap_spec::Op& op) {
    const auto* d = std::get_if<gap_spec::OpDivide>(&op);
    if (d == nullptr) {
      count_ = 0;
      return 0;
    }
    ++count_;
    if (d->b == 0U) {
#ifdef GAP_CRASH_MUTANT
      std::abort();
#endif
#ifdef GAP_AFTER_RESET_MUTANT
      return 7;
#else
      return count_ == 1U ? std::uint8_t{0} : std::uint8_t{7};
#endif
    }
#ifdef GAP_DIVIDE_MUTANT
    if (d->b == 3U) return 0;
#endif
    return static_cast<std::uint8_t>(d->a / d->b);
  }

  [[nodiscard]] std::uint32_t observe() const { return count_; }

 private:
  std::uint32_t count_ = 1;
};

}
