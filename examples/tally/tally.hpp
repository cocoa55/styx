#pragma once

#include "tally_contract.hpp"

#include <cstdint>
#include <expected>
#include <variant>

namespace example {

class Tally {
 public:
  using Config = styx::tally::Config;
  using Op = styx::tally::Op;

  [[nodiscard]] static std::expected<Tally, std::monostate> create(const Config& config) { return Tally(config.limit); }

  [[nodiscard]] std::expected<std::uint16_t, styx::tally::Overflow> step(const Op& op) {
    if (const auto* add = std::get_if<styx::tally::OpAdd>(&op)) {
      const std::uint32_t next = std::uint32_t{total_} + add->n;
#ifdef TALLY_MUTANT
      if (next > std::uint32_t{limit_} + 1U) return std::unexpected(styx::tally::Overflow::overflow);
#else
      if (next > limit_) return std::unexpected(styx::tally::Overflow::overflow);
#endif
      total_ = static_cast<std::uint16_t>(next);
      return total_;
    }
    total_ = 0;
    return std::uint16_t{0};
  }

  [[nodiscard]] std::uint16_t observe() const { return total_; }

 private:
  explicit Tally(std::uint16_t limit) : limit_(limit) {}

  std::uint16_t limit_;
  std::uint16_t total_ = 0;
};

}
