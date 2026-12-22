#pragma once

#include "csv_contract.hpp"

#include <bias.hpp>

#include <cstdint>
#include <expected>
#include <variant>

[[nodiscard]] std::uint32_t sum_of(const styx::csv::Op& op);

namespace styx_test {

class Biased {
 public:
  [[nodiscard]] static std::expected<Biased, std::monostate> create(const styx::csv::Config&) { return Biased{}; }

  [[nodiscard]] std::uint32_t step(const styx::csv::Op& op) { return sum_of(op) + kBias; }

  [[nodiscard]] std::monostate observe() const { return {}; }
};

}
