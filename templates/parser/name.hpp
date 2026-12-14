#pragma once

#include "@name@_contract.hpp"
#include "styx_feed.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <variant>
#include <vector>

namespace @name@_adapter {

namespace cs = styx::@name@;

class Adapter {
 public:
  [[nodiscard]] static std::expected<Adapter, std::monostate> create(const std::monostate&) { return Adapter{}; }

  [[nodiscard]] cs::Reply step(const cs::Op& op) {
    const auto& parse = std::get<cs::OpParse>(op);
    const std::vector<std::uint8_t> input = cs::spec_input(op);
    std::vector<std::uint8_t> payload;
    for (const std::span<const std::uint8_t> piece : styx::feed::pieces(input, parse.cuts)) {
      payload.insert(payload.end(), piece.begin(), piece.end());
    }
    return cs::ReplyResult{cs::Status::done, payload, {}};
  }

  [[nodiscard]] std::monostate observe() const { return {}; }
};

}
