#pragma once

#include "lru_cache_contract.hpp"

#include <lrucache.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <stdexcept>
#include <variant>

namespace styx::upstream::lru_cache {

namespace spec = styx::lru_cache::spec;
using styx::lru_cache::OpContains;
using styx::lru_cache::OpGet;
using styx::lru_cache::OpPut;
using styx::lru_cache::ReplyPresent;
using styx::lru_cache::ReplyStored;
using styx::lru_cache::ReplyValue;

class Adapter {
 public:
  [[nodiscard]] static std::expected<Adapter, spec::InitError> create(const spec::Config& config) {
    return Adapter(static_cast<std::size_t>(config.maxSize));
  }

  [[nodiscard]] spec::Response step(const spec::Op& op) {
    return std::visit([this](const auto& o) { return apply(o); }, op);
  }

  [[nodiscard]] spec::Observable observe() const {
    return spec::Observable{static_cast<std::uint64_t>(cache_.size())};
  }

 private:
  explicit Adapter(std::size_t max_size) : cache_(max_size) {}

  spec::Response apply(const OpPut& o) {
    cache_.put(o.key, o.value);
    return ReplyStored{};
  }

  spec::Response apply(const OpGet& o) {
    try {
      return ReplyValue{cache_.get(o.key)};
    } catch (const std::range_error&) {
      return ReplyValue{std::nullopt};
    }
  }

  spec::Response apply(const OpContains& o) { return ReplyPresent{cache_.exists(o.key)}; }

  cache::lru_cache<std::uint8_t, std::int64_t> cache_;
};

static_assert(styx::lru_cache::Implementation<Adapter>);

}
