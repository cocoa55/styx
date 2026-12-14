#pragma once

#include "tally_contract.hpp"

#include <cstdint>
#include <expected>
#include <numeric>
#include <variant>

extern "C" int tally_try_add(std::uint16_t limit, std::uint16_t* total, std::uint16_t n);

namespace example {

class LinkedTally {
 public:
  using Config = styx::tally::Config;
  using Op = styx::tally::Op;

  [[nodiscard]] static std::expected<LinkedTally, std::monostate> create(const Config& config) {
    return LinkedTally(config.limit);
  }

  [[nodiscard]] std::expected<std::uint16_t, styx::tally::Overflow> step(const Op& op) {
    if (const auto* add = std::get_if<styx::tally::OpAdd>(&op)) {
      if (tally_try_add(limit_, &total_, add->n) != 0) return std::unexpected(styx::tally::Overflow::overflow);
      return total_;
    }
    if (const auto* all = std::get_if<styx::tally::OpAddAll>(&op)) {
      const auto sum = std::accumulate(all->b.items.begin(), all->b.items.end(), std::uint32_t{0});
      if (sum > limit_ || tally_try_add(limit_, &total_, static_cast<std::uint16_t>(sum)) != 0) {
        return std::unexpected(styx::tally::Overflow::overflow);
      }
      return total_;
    }
    total_ = 0;
    return std::uint16_t{0};
  }

  [[nodiscard]] std::uint16_t observe() const { return total_; }

 private:
  explicit LinkedTally(std::uint16_t limit) : limit_(limit) {}

  std::uint16_t limit_;
  std::uint16_t total_ = 0;
};

}
