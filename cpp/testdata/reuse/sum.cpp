#include "csv_contract.hpp"

#include <cstdint>

#ifndef SUM_START
#define SUM_START 0U
#endif

#ifdef SUM_USES_START
std::uint32_t sum_start();
#endif

std::uint32_t sum_of(const styx::csv::Op& op) {
#ifdef SUM_USES_START
  std::uint32_t total = sum_start();
#else
  std::uint32_t total = SUM_START;
#endif
  for (const auto x : op.xs) total += x;
  return total;
}
