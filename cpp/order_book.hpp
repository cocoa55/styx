#pragma once

#include "order_book_contract.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <variant>

namespace styx::order_book {

class OrderBook {
 public:
  [[nodiscard]] static std::expected<OrderBook, InitError> create(const Config& config) {
    if (config.maxOrders == 0) return std::unexpected(InitError::zeroCapacity);
    return OrderBook(config.maxOrders);
  }

  [[nodiscard]] spec::Response step(const Op& op) {
    if (const auto* limit = std::get_if<OpLimit>(&op)) return on_limit(*limit);
    if (const auto* market = std::get_if<OpMarket>(&op)) return on_market(*market);
    return on_cancel(std::get<OpCancel>(op));
  }

  [[nodiscard]] Observable observe() const {
    return Observable{static_cast<std::uint64_t>(index_.size()), best(bids_), best(asks_)};
  }

 private:
  struct Resting {
    std::uint64_t id;
    std::uint32_t qty;
  };

  struct Fill {
    std::uint64_t filled = 0;
    std::uint64_t fills = 0;
    std::optional<std::int64_t> last;
  };

  using Queue = std::deque<Resting>;
  using Bids = std::map<std::int64_t, Queue, std::greater<>>;
  using Asks = std::map<std::int64_t, Queue, std::less<>>;

  explicit OrderBook(std::uint32_t max_orders) : max_orders_(max_orders) {}

  template <class Levels, class Crosses>
  Fill sweep(Levels& levels, std::uint32_t qty, Crosses crosses) {
    Fill f;
    std::uint64_t remaining = qty;
    while (remaining != 0 && !levels.empty() && crosses(levels.begin()->first)) {
      auto level = levels.begin();
      Queue& queue = level->second;
      while (remaining != 0 && !queue.empty()) {
        Resting& front = queue.front();
        f.fills += 1;
        f.last = level->first;
        if (front.qty <= remaining) {
          remaining -= front.qty;
          f.filled += front.qty;
          index_.erase(front.id);
          queue.pop_front();
        } else {
          front.qty = static_cast<std::uint32_t>(front.qty - remaining);
          f.filled += remaining;
          remaining = 0;
        }
      }
      if (queue.empty()) levels.erase(level);
    }
    return f;
  }

  template <class Levels>
  static std::optional<Level> best(const Levels& levels) {
    if (levels.empty()) return std::nullopt;
    std::uint64_t total = 0;
    for (const Resting& r : levels.begin()->second) total += r.qty;
    return Level{levels.begin()->first, total};
  }

  static spec::Response executed(const Fill& f, std::uint32_t rested) {
    return Report{ReportExecuted{f.filled, f.fills, f.last, rested}};
  }

  spec::Response on_limit(const OpLimit& op) {
    if (op.qty == 0) return std::unexpected(BookError::zeroQuantity);
    if (op.price <= 0) return std::unexpected(BookError::invalidPrice);
    if (index_.contains(op.id)) return std::unexpected(BookError::duplicateId);
#ifdef STYX_M4_CAPACITY_MUTANT
    if (index_.size() > max_orders_) return std::unexpected(BookError::bookFull);
#else
    if (index_.size() >= max_orders_) return std::unexpected(BookError::bookFull);
#endif
    const bool buy = op.side == Side::buy;
    const Fill f = buy ? sweep(asks_, op.qty, [&](std::int64_t p) { return p <= op.price; })
                       : sweep(bids_, op.qty, [&](std::int64_t p) { return op.price <= p; });
    const auto rest = static_cast<std::uint32_t>(op.qty - f.filled);
    if (rest != 0) {
      Queue& queue = buy ? bids_[op.price] : asks_[op.price];
#ifdef STYX_M4_MUTANT
      queue.push_front(Resting{op.id, rest});
#else
      queue.push_back(Resting{op.id, rest});
#endif
      index_.emplace(op.id, Locator{buy, op.price});
    }
    return executed(f, rest);
  }

  spec::Response on_market(const OpMarket& op) {
    if (op.qty == 0) return std::unexpected(BookError::zeroQuantity);
    const auto always = [](std::int64_t) { return true; };
    const Fill f = op.side == Side::buy ? sweep(asks_, op.qty, always) : sweep(bids_, op.qty, always);
    return executed(f, 0);
  }

  template <class Levels>
  static std::uint32_t remove(Levels& levels, std::int64_t price, std::uint64_t id) {
    const auto level = levels.find(price);
    Queue& queue = level->second;
    std::uint32_t qty = 0;
    for (auto it = queue.begin(); it != queue.end(); ++it) {
      if (it->id == id) {
        qty = it->qty;
        queue.erase(it);
        break;
      }
    }
    if (queue.empty()) levels.erase(level);
    return qty;
  }

  spec::Response on_cancel(const OpCancel& op) {
    const auto it = index_.find(op.id);
    if (it == index_.end()) return std::unexpected(BookError::unknownId);
    const Locator loc = it->second;
    index_.erase(it);
    const std::uint32_t qty = loc.buy ? remove(bids_, loc.price, op.id) : remove(asks_, loc.price, op.id);
    return Report{ReportCanceled{qty}};
  }

  struct Locator {
    bool buy;
    std::int64_t price;
  };

  std::uint32_t max_orders_;
  Bids bids_;
  Asks asks_;
  std::unordered_map<std::uint64_t, Locator> index_;
};

static_assert(Implementation<OrderBook>);

}
