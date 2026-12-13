#pragma once

#include "inbox_contract.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace styx::inbox {

class Inbox {
 public:
  [[nodiscard]] static std::expected<Inbox, InitError> create(const Config& config) {
    if (config.capacity == 0) return std::unexpected(InitError::zeroCapacity);
    return Inbox(config.capacity);
  }

  [[nodiscard]] Reply step(const Op& op) {
    if (const auto* post = std::get_if<OpPost>(&op)) {
      std::uint8_t count = 0;
      for (const auto& body : post->bodies) {
        if (msgs_.size() >= capacity_) break;
        msgs_.emplace_back(post->topic, body);
        ++count;
      }
      return ReplyPosted{count};
    }
    if (std::holds_alternative<OpTake>(op)) {
      if (msgs_.empty()) return ReplyEmpty{};
#ifdef STYX_M5_OOB_MUTANT
      const std::vector<std::size_t> slots(msgs_.size());
      if (slots.size() == 3) static_cast<void>(slots[3]);
#endif
      auto [topic, body] = std::move(msgs_.front());
      msgs_.pop_front();
      return ReplyMessage{std::move(topic), std::move(body)};
    }
    const auto& topic = std::get<OpDrop>(op).topic;
#ifdef STYX_M5_MUTANT
    const auto removed = std::erase_if(msgs_, [&topic](const auto& m) { return m.first.starts_with(topic); });
#else
    const auto removed = std::erase_if(msgs_, [&topic](const auto& m) { return m.first == topic; });
#endif
    return ReplyDropped{static_cast<std::uint8_t>(removed)};
  }

  [[nodiscard]] Observable observe() const {
    Observable obs{static_cast<std::uint8_t>(msgs_.size()), {}, 0};
    for (const auto& [topic, body] : msgs_) {
      obs.topics.push_back(topic);
      obs.bytes += static_cast<std::uint32_t>(body.size());
    }
    return obs;
  }

 private:
  explicit Inbox(std::size_t capacity) : capacity_(capacity) {}

  std::deque<std::pair<std::string, std::vector<std::uint8_t>>> msgs_;
  std::size_t capacity_;
};

static_assert(Implementation<Inbox>);

}
