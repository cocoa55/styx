#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace styx::feed {

[[nodiscard]] inline std::vector<std::span<const std::uint8_t>> pieces(std::span<const std::uint8_t> input,
                                                                       std::uint32_t cuts) {
  std::vector<std::span<const std::uint8_t>> out;
  std::uint32_t rng = cuts | 1U;
  std::size_t pos = 0;
  while (pos < input.size()) {
    rng = rng * 1103515245U + 12345U;
    const std::size_t n = std::min<std::size_t>(1U + (rng >> 16U) % 23U, input.size() - pos);
    out.push_back(input.subspan(pos, n));
    pos += n;
  }
  return out;
}

}
