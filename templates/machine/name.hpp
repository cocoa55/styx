#pragma once

#include "@name@_contract.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <optional>
#include <variant>

namespace @name@_adapter {

namespace cs = styx::@name@;

class Adapter {
 public:
  [[nodiscard]] static std::expected<Adapter, std::monostate> create(const cs::Config& config) {
    if (config.capacity == 0) return std::unexpected(std::monostate{});
    return Adapter{config.capacity};
  }

  [[nodiscard]] std::optional<std::uint16_t> step(const cs::Op& op) {
    if (const auto* push = std::get_if<cs::OpPush>(&op)) {
      if (items_.size() >= capacity_) return push->value;
      items_.push_back(push->value);
      return std::nullopt;
    }
    if (items_.empty()) return std::nullopt;
    const std::uint16_t front = items_.front();
    items_.pop_front();
    return front;
  }

  [[nodiscard]] std::uint32_t observe() const { return static_cast<std::uint32_t>(items_.size()); }

 private:
  explicit Adapter(std::size_t capacity) : capacity_(capacity) {}

  std::size_t capacity_;
  std::deque<std::uint16_t> items_;
};

}
