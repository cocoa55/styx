#pragma once

#include "spsc_queue_contract.hpp"

#include <rigtorp/SPSCQueue.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

namespace styx::upstream::spsc_queue {

namespace spec = styx::spsc_queue::spec;
using styx::spsc_queue::OpFront;
using styx::spsc_queue::OpPop;
using styx::spsc_queue::OpTryConsume;
using styx::spsc_queue::OpTryConsumeThrow;
using styx::spsc_queue::OpTryPop;
using styx::spsc_queue::OpTryPopThrow;
using styx::spsc_queue::OpTryPush;
using styx::spsc_queue::OpTryPushThrow;
using styx::spsc_queue::ReplyAccepted;
using styx::spsc_queue::ReplyItem;
using styx::spsc_queue::ReplyThrew;

struct Fault : std::runtime_error {
  Fault() : std::runtime_error("injected") {}
};

inline thread_local bool g_throw_on_assign = false;

class Item {
 public:
  Item() = default;
  explicit Item(std::int64_t v) : value_(v), heap_(payload(v)) {}
  Item(std::int64_t v, bool fail) : Item(v) {
    if (fail) throw Fault{};
  }
  Item(const Item&) = default;
  Item(Item&&) noexcept = default;
  Item& operator=(const Item& other) {
    if (g_throw_on_assign) throw Fault{};
    value_ = other.value_;
    heap_ = other.heap_;
    return *this;
  }
  Item& operator=(Item&&) = delete;
  ~Item() = default;

  [[nodiscard]] std::optional<std::int64_t> read() const {
    if (heap_ != payload(value_)) return std::nullopt;
    return value_;
  }

 private:
  static std::string payload(std::int64_t v) { return std::string(48, '#') + std::to_string(v); }

  std::int64_t value_ = 0;
  std::string heap_;
};

class Adapter {
 public:
  using Queue = rigtorp::SPSCQueue<Item>;

  [[nodiscard]] static bool allows_op(std::size_t tid, std::size_t num_threads, const spec::Op& op) noexcept {
    if (num_threads < 2) return false;
    const bool is_producer = std::holds_alternative<OpTryPush>(op) || std::holds_alternative<OpTryPushThrow>(op);
    return is_producer ? tid == 0 : tid == 1;
  }

  [[nodiscard]] static std::expected<Adapter, spec::InitError> create(const spec::Config& config) {
    return Adapter(std::make_unique<Queue>(static_cast<std::size_t>(config.capacity)));
  }

  [[nodiscard]] spec::Response step(const spec::Op& op) {
    return std::visit([this](const auto& o) { return apply(o); }, op);
  }

  [[nodiscard]] spec::Observable observe() const {
    return spec::Observable{static_cast<std::uint64_t>(q_->size()), q_->empty(),
                            static_cast<std::uint64_t>(q_->capacity())};
  }

 private:
  explicit Adapter(std::unique_ptr<Queue> q) : q_(std::move(q)) {}

  spec::Response apply(const OpTryPush& o) { return ReplyAccepted{q_->try_push(Item(o.value))}; }

  spec::Response apply(const OpTryPushThrow& o) {
    try {
      return ReplyAccepted{q_->try_emplace(o.value, true)};
    } catch (const Fault&) {
      return ReplyThrew{};
    }
  }

  spec::Response apply(const OpFront&) {
    const Item* front = q_->front();
    if (front == nullptr) return ReplyItem{std::nullopt};
    return ReplyItem{front->read()};
  }

  spec::Response apply(const OpPop&) {
    if (q_->front() == nullptr) return ReplyAccepted{false};
    q_->pop();
    return ReplyAccepted{true};
  }

  spec::Response apply(const OpTryPop&) {
    Item out;
    if (!q_->try_pop(out)) return ReplyItem{std::nullopt};
    return ReplyItem{out.read()};
  }

  spec::Response apply(const OpTryPopThrow&) {
    Item out;
    g_throw_on_assign = true;
    try {
      const bool ok = q_->try_pop(out);
      g_throw_on_assign = false;
      return ReplyAccepted{ok};
    } catch (const Fault&) {
      g_throw_on_assign = false;
      return ReplyThrew{};
    }
  }

  spec::Response apply(const OpTryConsume&) {
    std::optional<std::int64_t> seen;
    if (!q_->try_consume([&seen](Item& item) { seen = item.read(); })) return ReplyItem{std::nullopt};
    return ReplyItem{seen};
  }

  spec::Response apply(const OpTryConsumeThrow&) {
    try {
      return ReplyAccepted{q_->try_consume([](Item&) { throw Fault{}; })};
    } catch (const Fault&) {
      return ReplyThrew{};
    }
  }

  std::unique_ptr<Queue> q_;
};

static_assert(styx::spsc_queue::Implementation<Adapter>);

}
