#pragma once

#include "tally_contract.hpp"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <numeric>
#include <variant>

namespace example {

class Tally {
 public:
  using Config = styx::tally::Config;
  using Op = styx::tally::Op;

  [[nodiscard]] static std::expected<Tally, std::monostate> create(const Config& config) { return Tally(config.limit); }

  [[nodiscard]] std::expected<std::uint16_t, styx::tally::Overflow> step(const Op& op) {
    if (const auto* add = std::get_if<styx::tally::OpAdd>(&op)) {
#ifdef TALLY_ADD_PROBE
      if (add->n > 600U) return std::uint16_t{0xffffU};
#endif
      return try_add(add->n);
    }
    if (const auto* all = std::get_if<styx::tally::OpAddAll>(&op)) {
      const auto& items = all->b.items;
#ifdef TALLY_BATCH_PROBE
      if (items.empty() || items.size() > 3U) return std::uint16_t{0xffffU};
#endif
#ifdef TALLY_BATCH_MUTANT
      if (std::ranges::any_of(items, [](std::uint16_t x) { return x >= 0x8000U; })) return std::uint16_t{0};
#endif
      return try_add(std::accumulate(items.begin(), items.end(), std::uint32_t{0}));
    }
    total_ = 0;
    return std::uint16_t{0};
  }

  [[nodiscard]] std::uint16_t observe() const { return total_; }

 private:
  explicit Tally(std::uint16_t limit) : limit_(limit) {}

  std::expected<std::uint16_t, styx::tally::Overflow> try_add(std::uint32_t n) {
    const std::uint32_t next = std::uint32_t{total_} + n;
#ifdef TALLY_MUTANT
    if (next > std::uint32_t{limit_} + 1U) return std::unexpected(styx::tally::Overflow::overflow);
#else
    if (next > limit_) return std::unexpected(styx::tally::Overflow::overflow);
#endif
    total_ = static_cast<std::uint16_t>(next);
    return total_;
  }

  std::uint16_t limit_;
  std::uint16_t total_ = 0;
};

}
