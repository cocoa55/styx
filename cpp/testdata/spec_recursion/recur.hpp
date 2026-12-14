#pragma once

#include "recur_contract.hpp"

#include <cstdint>
#include <expected>
#include <variant>

namespace styx_test {

class Recur {
 public:
  using Config = styx::recur::Config;
  using Op = styx::recur::Op;

  [[nodiscard]] static std::expected<Recur, std::monostate> create(const Config&) { return Recur{}; }

  [[nodiscard]] std::uint32_t step(const Op& op) { return op == Op::push ? ++size_ : 0U; }

  [[nodiscard]] std::monostate observe() const { return {}; }

 private:
  std::uint32_t size_ = 0;
};

}
