#pragma once

#include "reader_writer_queue_contract.hpp"

#include <readerwriterqueue/readerwriterqueue.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <utility>
#include <variant>

namespace styx::upstream::reader_writer_queue {

namespace spec = styx::reader_writer_queue::spec;
using styx::reader_writer_queue::OpEmplace;
using styx::reader_writer_queue::OpEnqueue;
using styx::reader_writer_queue::OpPeek;
using styx::reader_writer_queue::OpPop;
using styx::reader_writer_queue::OpTryDequeue;
using styx::reader_writer_queue::ReplyAccepted;
using styx::reader_writer_queue::ReplyItem;

struct Item {
  Item() noexcept = default;
  explicit Item(std::int64_t v) noexcept : value(v) {}
  std::int64_t value = 0;
};

class Adapter {
 public:
  using Queue = moodycamel::ReaderWriterQueue<Item>;

  [[nodiscard]] static bool allows_op(std::size_t tid, std::size_t num_threads, const spec::Op& op) noexcept {
    if (num_threads < 2) return false;
    const bool is_producer = std::holds_alternative<OpEnqueue>(op) || std::holds_alternative<OpEmplace>(op);
#ifdef STYX_RWQ_MULTI_CONSUMER_RACE
    return is_producer ? tid == 0 : tid >= 1;
#else
    return is_producer ? tid == 0 : tid == 1;
#endif
  }

  [[nodiscard]] static std::expected<Adapter, spec::InitError> create(const spec::Config& config) {
    const std::size_t cap = std::max<std::size_t>(config.initialCapacity, 1);
    return Adapter(std::make_unique<Queue>(cap));
  }

  [[nodiscard]] spec::Response step(const spec::Op& op) {
    return std::visit([this](const auto& o) { return apply(o); }, op);
  }

  [[nodiscard]] spec::Observable observe() const {
    return spec::Observable{static_cast<std::uint64_t>(q_->size_approx())};
  }

 private:
  explicit Adapter(std::unique_ptr<Queue> q) : q_(std::move(q)) {}

  spec::Response apply(const OpEnqueue& o) { return ReplyAccepted{q_->enqueue(Item(o.value))}; }

  spec::Response apply(const OpEmplace& o) { return ReplyAccepted{q_->emplace(o.value)}; }

  spec::Response apply(const OpTryDequeue&) {
    Item out{};
    if (!q_->try_dequeue(out)) return ReplyItem{std::nullopt};
    return ReplyItem{out.value};
  }

  spec::Response apply(const OpPeek&) {
    const Item* front = q_->peek();
    if (front == nullptr) return ReplyItem{std::nullopt};
    return ReplyItem{front->value};
  }

  spec::Response apply(const OpPop&) { return ReplyAccepted{q_->pop()}; }

  std::unique_ptr<Queue> q_;
};

static_assert(styx::reader_writer_queue::Implementation<Adapter>);

}
