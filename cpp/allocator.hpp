#pragma once

#include "allocator_contract.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <variant>
#include <vector>

namespace styx::allocator {

class Allocator {
 public:
  [[nodiscard]] static std::expected<Allocator, InitError> create(const Config& config) {
    if (config.poolSize == 0) return std::unexpected(InitError::zeroPool);
    if (config.poolSize > 4096) return std::unexpected(InitError::poolTooLarge);
    return Allocator(config.poolSize);
  }

  [[nodiscard]] spec::Response step(const Op& op) {
#ifdef STYX_ALLOC_HEAP_MUTANT
    std::vector<std::uint32_t> scratch(32, 0);
    if (scratch.empty()) return std::unexpected(AllocError::outOfMemory);
#endif
    if (const auto* a = std::get_if<OpAlloc>(&op)) return on_alloc(*a);
    return on_free(std::get<OpFree>(op));
  }

  [[nodiscard]] Observable observe() const {
    return Observable{live_blocks_, live_bytes_};
  }

  [[nodiscard]] bool check_invariants() const {
    std::uint32_t cursor = 0;
    std::uint32_t blocks = 0;
    std::uint32_t bytes = 0;
    bool prev_free = false;
    for (std::size_t i = 0; i < count_; ++i) {
      const Segment& seg = segs_[i];
      if (seg.size == 0 || seg.addr != cursor) return false;
      if (seg.is_free && prev_free) return false;
      if (!seg.is_free) {
        ++blocks;
        bytes += seg.size;
      }
      cursor += seg.size;
      prev_free = seg.is_free;
    }
    return cursor == pool_size_ && blocks == live_blocks_ && bytes == live_bytes_;
  }

 private:
  struct Segment {
    std::uint32_t addr = 0;
    std::uint32_t size = 0;
    bool is_free = true;
  };

  explicit Allocator(std::uint32_t pool_size)
      : pool_size_(pool_size), segs_(static_cast<std::size_t>(pool_size) * 2U + 2U) {
    segs_[0] = Segment{0, pool_size, true};
    count_ = 1;
  }

  static bool is_pow2(std::uint32_t a) noexcept { return a != 0 && (a & (a - 1U)) == 0; }

  void insert_at(std::size_t idx, Segment seg) noexcept {
    for (std::size_t i = count_; i > idx; --i) segs_[i] = segs_[i - 1];
    segs_[idx] = seg;
    ++count_;
  }

  void erase_at(std::size_t idx) noexcept {
    for (std::size_t i = idx; i + 1 < count_; ++i) segs_[i] = segs_[i + 1];
    --count_;
  }

  spec::Response on_alloc(const OpAlloc& op) {
    if (op.size == 0 || !is_pow2(op.align)) return std::unexpected(AllocError::invalidArgs);
    if (op.size > pool_size_) return std::unexpected(AllocError::outOfMemory);

    // Best-fit strategy (deliberately different from naive first-fit to prove RelationalSpec non-determinism).
    std::size_t best_idx = count_;
    std::uint32_t best_waste = pool_size_ + 1U;
    std::uint32_t best_start = 0;

    for (std::size_t i = 0; i < count_; ++i) {
      const Segment& seg = segs_[i];
      if (!seg.is_free) continue;
      const std::uint64_t end = static_cast<std::uint64_t>(seg.addr) + seg.size;
      const std::uint64_t aligned =
          (static_cast<std::uint64_t>(seg.addr) + op.align - 1U) & ~(static_cast<std::uint64_t>(op.align) - 1U);
      if (aligned + op.size <= end) {
        const auto waste = static_cast<std::uint32_t>(seg.size - op.size);
        if (waste < best_waste) {
          best_waste = waste;
          best_idx = i;
          best_start = static_cast<std::uint32_t>(aligned);
        }
      }
    }

    if (best_idx == count_) return std::unexpected(AllocError::outOfMemory);

    const Segment orig = segs_[best_idx];
    const std::uint32_t prefix = best_start - orig.addr;
    const std::uint32_t suffix = (orig.addr + orig.size) - (best_start + op.size);

    std::size_t cur = best_idx;
    if (prefix > 0) {
      segs_[cur] = Segment{orig.addr, prefix, true};
      insert_at(cur + 1, Segment{best_start, op.size, false});
      ++cur;
    } else {
      segs_[cur] = Segment{best_start, op.size, false};
    }
    if (suffix > 0) {
      insert_at(cur + 1, Segment{best_start + op.size, suffix, true});
    }
    ++live_blocks_;
    live_bytes_ += op.size;
#ifdef STYX_ALLOC_OVERLAP_MUTANT
    if (live_blocks_ >= 2 && best_start > 0) return 0;
#endif
    return best_start;
  }

  spec::Response on_free(const OpFree& op) {
    for (std::size_t i = 0; i < count_; ++i) {
      if (!segs_[i].is_free && segs_[i].addr == op.addr) {
        const std::uint32_t freed_size = segs_[i].size;
        segs_[i].is_free = true;
        --live_blocks_;
        live_bytes_ -= freed_size;
#ifndef STYX_ALLOC_INV_MUTANT
        if (i + 1 < count_ && segs_[i + 1].is_free) {
          segs_[i].size += segs_[i + 1].size;
          erase_at(i + 1);
        }
        if (i > 0 && segs_[i - 1].is_free) {
          segs_[i - 1].size += segs_[i].size;
          erase_at(i);
        }
#endif
        return freed_size;
      }
    }
    return std::unexpected(AllocError::invalidFree);
  }

  std::uint32_t pool_size_ = 0;
  std::vector<Segment> segs_;
  std::size_t count_ = 0;
  std::uint32_t live_blocks_ = 0;
  std::uint32_t live_bytes_ = 0;
};

static_assert(Implementation<Allocator>);

}  // namespace styx::allocator
