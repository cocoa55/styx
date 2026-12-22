#pragma once

#include "mpmc_queue_contract.hpp"
#include "styx_sched.hpp"

#include <rigtorp/MPMCQueue.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

namespace styx::upstream::mpmc_queue {

namespace spec = styx::mpmc_queue::spec;
using styx::mpmc_queue::OpTryConsume;
using styx::mpmc_queue::OpTryEmplace;
using styx::mpmc_queue::OpTryPop;
using styx::mpmc_queue::OpTryPush;
using styx::mpmc_queue::ReplyAccepted;
using styx::mpmc_queue::ReplyItem;

struct Item {
  Item() noexcept = default;
  explicit Item(std::int64_t v) noexcept : value(v) {
    for (std::size_t i = 0; i < words.size(); ++i) {
      words[i] = static_cast<std::uint64_t>(v) ^ (0x9e3779b97f4a7c15ULL * (i + 1U));
    }
    styx::sched::preempt_point();
  }
  Item(const Item&) noexcept = default;
  Item(Item&&) noexcept = default;
  Item& operator=(const Item&) noexcept = default;
  Item& operator=(Item&&) noexcept = default;
  ~Item() noexcept = default;

  [[nodiscard]] std::optional<std::int64_t> read() const noexcept {
    for (std::size_t i = 0; i < words.size(); ++i) {
      if (words[i] != (static_cast<std::uint64_t>(value) ^ (0x9e3779b97f4a7c15ULL * (i + 1U)))) {
        return std::nullopt;
      }
    }
    return value;
  }

  std::int64_t value = 0;
  std::array<std::uint64_t, 8> words{};
};

static_assert(std::is_nothrow_destructible_v<Item>);
static_assert(std::is_nothrow_constructible_v<Item, std::int64_t>);
static_assert(std::is_nothrow_copy_constructible_v<Item>);
static_assert(std::is_nothrow_move_assignable_v<Item>);

class Adapter {
 public:
  using Queue = rigtorp::MPMCQueue<Item>;

#ifdef STYX_MPMC_SPSC
  [[nodiscard]] static bool allows_op(std::size_t tid, std::size_t num_threads, const spec::Op& op) noexcept {
    if (num_threads < 2) return false;
    const bool is_producer = std::holds_alternative<OpTryPush>(op) || std::holds_alternative<OpTryEmplace>(op);
    return is_producer ? tid == 0 : tid == 1;
  }
#elifdef STYX_MPMC_BLOCKING_DEADLOCK
  [[nodiscard]] static bool allows_op(std::size_t, std::size_t, const spec::Op& op) noexcept {
    return std::holds_alternative<OpTryPop>(op);
  }
#endif

  [[nodiscard]] static std::expected<Adapter, spec::InitError> create(const spec::Config& config) {
    const std::size_t cap = std::max<std::size_t>(config.capacity, 1);
    return Adapter(cap, std::make_unique<Queue>(cap));
  }

  [[nodiscard]] spec::Response step(const spec::Op& op) {
    return std::visit([this](const auto& o) { return apply(o); }, op);
  }

  [[nodiscard]] spec::Observable observe() const {
    const std::ptrdiff_t n = q_->size();
    return spec::Observable{static_cast<std::uint64_t>(n > 0 ? n : 0), q_->empty()};
  }

  [[nodiscard]] bool check_invariants() const {
    const std::ptrdiff_t n = q_->size();
    return n >= 0 && static_cast<std::size_t>(n) <= capacity_ && q_->empty() == (n <= 0);
  }

 private:
  explicit Adapter(std::size_t capacity, std::unique_ptr<Queue> q) : capacity_(capacity), q_(std::move(q)) {}

  spec::Response apply(const OpTryPush& o) { return ReplyAccepted{q_->try_push(Item(o.value))}; }

  spec::Response apply(const OpTryEmplace& o) { return ReplyAccepted{q_->try_emplace(o.value)}; }

  spec::Response apply(const OpTryPop&) {
    Item out{};
#ifdef STYX_MPMC_BLOCKING_DEADLOCK
    q_->pop(out);
    return ReplyItem{out.read()};
#else
    if (!q_->try_pop(out)) return ReplyItem{std::nullopt};
    return ReplyItem{out.read()};
#endif
  }

  spec::Response apply(const OpTryConsume&) {
    std::optional<std::int64_t> seen;
    if (!q_->try_consume([&seen](Item&& item) noexcept { seen = item.read(); })) return ReplyItem{std::nullopt};
    return ReplyItem{seen};
  }

  std::size_t capacity_ = 0;
  std::unique_ptr<Queue> q_;
};

static_assert(styx::mpmc_queue::Implementation<Adapter>);

}
