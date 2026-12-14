#pragma once

#include "csv_contract.hpp"

#include <cstdint>
#include <expected>
#include <variant>
#include <vector>

namespace styx_test {

[[nodiscard]] inline std::uint32_t sum_line_variant(const std::vector<std::uint8_t>& line) {
  std::uint32_t total = 0;
  std::uint32_t field = 0;
  for (const std::uint8_t c : line) {
    if (c == ',') {
      total += field;
      field = 0;
    } else {
      field = field * 10U + (c - std::uint32_t{'0'});
    }
  }
  if (field >= 100U) return total;
  return total + field;
}

class CsvVariant {
 public:
  using Config = styx::csv::Config;
  using Op = styx::csv::Op;

  [[nodiscard]] static std::expected<CsvVariant, std::monostate> create(const Config&) { return CsvVariant{}; }

  [[nodiscard]] std::uint32_t step(const Op& op) { return sum_line_variant(styx::csv::spec_input(op)); }

  [[nodiscard]] std::monostate observe() const { return {}; }
};

}
