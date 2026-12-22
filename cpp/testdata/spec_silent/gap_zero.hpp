#pragma once

#include "gap_contract.hpp"

#include <cstdint>
#include <expected>
#include <variant>

namespace styx_test {

class GapZero {
 public:
  [[nodiscard]] static std::expected<GapZero, std::monostate> create(const styx::gap::Config&) { return GapZero{}; }

  [[nodiscard]] std::uint8_t step(const styx::gap::Op& op) {
    const auto* d = std::get_if<styx::gap::OpDivide>(&op);
    if (d == nullptr) {
      count_ = 0;
      return 0;
    }
    ++count_;
    return d->b == 0U ? std::uint8_t{0} : static_cast<std::uint8_t>(d->a / d->b);
  }

  [[nodiscard]] std::uint32_t observe() const { return count_; }

 private:
  std::uint32_t count_ = 1;
};

}
