#pragma once

#include "limit_contract.hpp"

#include <cstdint>
#include <expected>
#include <variant>

namespace styx_test {

class Limit {
 public:
  [[nodiscard]] static std::expected<Limit, std::monostate> create(const styx::limit::Config&) { return Limit{}; }

  [[nodiscard]] bool step(const styx::limit::Op& op) { return std::get<styx::limit::OpSeek>(op).at_ < 33554432U; }

  [[nodiscard]] std::uint32_t observe() const { return 0; }
};

}
