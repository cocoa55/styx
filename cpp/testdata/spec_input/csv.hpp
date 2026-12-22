#pragma once

#include "csv_contract.hpp"

#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <variant>
#include <vector>

namespace styx_test {

#ifdef CSV_STARTUP_MUTANT
inline const bool kStarted = [] {
  std::abort();
  return true;
}();
#endif

[[nodiscard]] inline std::uint32_t sum_line(const std::vector<std::uint8_t>& line) {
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
#ifdef CSV_DROP_LAST_MUTANT
  if (field >= 100U) return total;
#endif
#ifdef CSV_CRASH_MUTANT
  if (field == 13U) std::abort();
#endif
#ifdef CSV_CRASH_ON_SHRINK_MUTANT
  if (field == 50U) std::abort();
#endif
#ifdef CSV_KILL_ON_SHRINK_MUTANT
  if (field == 50U) static_cast<void>(std::raise(SIGKILL));
#endif
#ifdef CSV_ABORT_ABOVE_200_MUTANT
  if (field > 200U) std::abort();
  if (field == 200U) return total;
#endif
#ifdef CSV_SEVEN_MUTANT
  if (field == 7U) return total;
#endif
  return total + field;
}

class Csv {
 public:
  using Config = styx::csv::Config;
  using Op = styx::csv::Op;

  [[nodiscard]] static std::expected<Csv, std::monostate> create(const Config&) { return Csv{}; }

  [[nodiscard]] std::uint32_t step(const Op& op) { return sum_line(styx::csv::spec_input(op)); }

  [[nodiscard]] std::monostate observe() const { return {}; }
};

}
