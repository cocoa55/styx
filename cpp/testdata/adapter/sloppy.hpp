#pragma once

#include "csv_contract.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <variant>
#include <vector>

namespace styx_test {

class Sloppy {
 public:
  [[nodiscard]] static std::expected<Sloppy, std::monostate> create(const styx::csv::Config&) {
    Sloppy s;
    s.start_ = 0U;
    return s;
  }

  [[nodiscard]] std::uint32_t step(const styx::csv::Op& op) {
    std::vector<std::uint32_t> wide;
    for (const std::uint8_t x : op.xs) wide.push_back(x);
#ifdef SLOPPY_NEEDS_LIBSTDCXX
    std::move_only_function<std::uint32_t(std::uint32_t, std::uint32_t)> add = [](std::uint32_t a, std::uint32_t b) { return a + b; };
#else
    const auto add = [](std::uint32_t a, std::uint32_t b) { return a + b; };
#endif
    std::uint32_t total = *start_;
    for (const std::uint32_t x : wide) total = add(total, x);
    return total;
  }

  [[nodiscard]] std::monostate observe() const { return {}; }

 private:
  std::optional<std::uint32_t> start_;
};

}
