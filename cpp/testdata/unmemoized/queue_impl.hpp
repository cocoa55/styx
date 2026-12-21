#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <variant>

namespace styx_test {

template <class SpecNs>
class ConcurrentQueue {
 public:
  using Config = typename SpecNs::Config;
  using Op = typename SpecNs::Op;
  using Response = typename SpecNs::Response;
  using Observable = typename SpecNs::Observable;
  using InitError = typename SpecNs::InitError;

  [[nodiscard]] static std::expected<ConcurrentQueue, InitError> create(const Config& cfg) {
    const std::size_t cap = std::max<std::size_t>(cfg.capacity, 1);
    return ConcurrentQueue(std::make_unique<Core>(cap));
  }

  [[nodiscard]] Response step(const Op& op) {
    if (const auto* p = std::get_if<typename SpecNs::OpTryPush>(&op)) return apply(*p);
    return apply(std::get<typename SpecNs::OpTryPop>(op));
  }

  [[nodiscard]] Observable observe() const {
    const std::lock_guard<std::mutex> lock(core_->mu);
    return Observable{static_cast<std::uint64_t>(core_->items.size())};
  }

  [[nodiscard]] bool check_invariants() const {
    const std::lock_guard<std::mutex> lock(core_->mu);
    return core_->capacity > 0 && core_->items.size() <= core_->capacity;
  }

 private:
  struct Core {
    explicit Core(std::size_t cap) : capacity(cap) {}
    std::size_t capacity;
    mutable std::mutex mu;
    std::deque<std::int64_t> items;
  };

  explicit ConcurrentQueue(std::unique_ptr<Core> core) : core_(std::move(core)) {}

  Response apply(const typename SpecNs::OpTryPush& o) {
    const std::lock_guard<std::mutex> lock(core_->mu);
    if (core_->items.size() >= core_->capacity) return typename SpecNs::ReplyAccepted{false};
    core_->items.push_back(o.value);
    return typename SpecNs::ReplyAccepted{true};
  }

  Response apply(const typename SpecNs::OpTryPop&) {
    const std::lock_guard<std::mutex> lock(core_->mu);
    if (core_->items.empty()) return typename SpecNs::ReplyItem{std::nullopt};
    const std::int64_t v = core_->items.front();
    core_->items.pop_front();
    return typename SpecNs::ReplyItem{v};
  }

  std::unique_ptr<Core> core_;
};

}
