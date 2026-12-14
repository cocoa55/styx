#pragma once

#include "hoist_contract.hpp"

#include <cstdint>
#include <expected>
#include <variant>

namespace styx_test {

class Hoist {
 public:
  using Config = styx::hoist::Config;
  using Op = styx::hoist::Op;

  [[nodiscard]] static std::expected<Hoist, std::monostate> create(const Config&) { return Hoist{}; }

  [[nodiscard]] std::uint32_t step(const Op& op) { return op == Op::push ? ++size_ : 0U; }

  [[nodiscard]] std::monostate observe() const { return {}; }

 private:
  std::uint32_t size_ = 0;
};

}
