#pragma once

#include "deep_contract.hpp"

#include <cstdint>
#include <expected>
#include <variant>

namespace styx_test {

class Deep {
 public:
  using Config = styx::deep::Config;
  using Op = styx::deep::Op;

  [[nodiscard]] static std::expected<Deep, std::monostate> create(const Config&) { return Deep{}; }

  [[nodiscard]] std::uint32_t step(const Op& op) {
    if (op == Op::push) return ++size_;
#ifdef DEEP_IMPL_SEGV
    if (size_ >= 3U) {
      volatile const std::uint32_t* missing = nullptr;
      return *missing;
    }
#endif
    return size_ >= 40U ? size_ << 21U : 0U;
  }

  [[nodiscard]] std::monostate observe() const { return {}; }

 private:
  std::uint32_t size_ = 0;
};

}
