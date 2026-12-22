#pragma once

#include "query_contract.hpp"

#include <cstdint>
#include <expected>
#include <type_traits>
#include <variant>

namespace styx_test {

class Query {
 public:
  [[nodiscard]] static std::expected<Query, std::monostate> create(const styx::query::Config& config) {
    if (config.unit) return std::unexpected(std::monostate{});
    return Query{};
  }

  [[nodiscard]] bool step(const styx::query::Op& op) {
    const auto* scan = std::get_if<styx::query::OpScan>(&op);
    if (scan != nullptr) return matches(scan->filter);
    if (const auto* within = std::get_if<styx::query::OpWithin>(&op)) {
#ifdef QUERY_BOUNDS_MUTANT
      return within->bounds.low < 10U;
#else
      return within->bounds.high != 77U;
#endif
    }
    if (const auto* extra = std::get_if<styx::query::OpExtra>(&op)) return extra->limits.empty();
    ++count_;
    return true;
  }

  [[nodiscard]] std::uint32_t observe() const { return count_; }

 private:
  static bool matches(const styx::query::Cond& cond) {
    if (const auto* below = std::get_if<styx::query::CondBelow>(&cond)) return below->limit > 5U;
#ifdef QUERY_NOT_NULL_MUTANT
    return false;
#else
    return std::get<styx::query::CondIsNull>(cond).negated;
#endif
  }

  static bool matches(const styx::query::Filter& filter) {
    return std::visit(
        [](const auto& f) {
          using F = std::decay_t<decltype(f)>;
          if constexpr (std::is_same_v<F, styx::query::FilterOne>) {
            return matches(f.a);
          } else if constexpr (std::is_same_v<F, styx::query::FilterBoth>) {
            return matches(f.a) && matches(f.b);
          } else {
            return matches(f.a) || matches(f.b) || matches(f.c);
          }
        },
        filter);
  }

  std::uint32_t count_ = 0;
};

}
