// M0: differential check of a C++23 LCG against the Lean-proved oracle via the C ABI.
#include "styx_ffi_bridge.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {

constexpr std::uint64_t kMul = 6364136223846793005ULL;
#ifdef STYX_M0_MUTANT
constexpr std::uint64_t kInc = 1442695040888963409ULL;
#else
constexpr std::uint64_t kInc = 1442695040888963407ULL;
#endif

[[nodiscard]] constexpr std::uint64_t next(std::uint64_t s) noexcept { return s * kMul + kInc; }

[[nodiscard]] constexpr std::uint64_t iter(std::uint64_t n, std::uint64_t s) noexcept {
  for (; n != 0; --n) s = next(s);
  return s;
}

static_assert(next(0) == kInc);
static_assert(iter(0, 42) == 42);

int g_failures = 0;

void expect_eq(const char* what, std::uint64_t seed, std::uint64_t cpp, std::uint64_t lean) {
  if (cpp != lean) {
    ++g_failures;
    std::fprintf(stderr, "MISMATCH %s seed=%llu cpp=%llu lean=%llu\n", what,
                 static_cast<unsigned long long>(seed), static_cast<unsigned long long>(cpp),
                 static_cast<unsigned long long>(lean));
  }
}

}  // namespace

int main() {
  styx_oracle_runtime_init();

  constexpr std::array<std::uint64_t, 5> seeds{0, 1, 42, 0x8000'0000'0000'0000ULL, ~0ULL};
  constexpr std::uint64_t kSteps = 100'000;

  for (const std::uint64_t seed : seeds) {
    std::uint64_t cpp = seed;
    std::uint64_t lean = seed;
    for (std::uint64_t i = 0; i < kSteps && g_failures == 0; ++i) {
      cpp = next(cpp);
      lean = styx_lcg_next(lean);
      expect_eq("next", seed, cpp, lean);
    }
    expect_eq("iter", seed, iter(kSteps, seed), styx_lcg_iter(kSteps, seed));
    // Mirrors the Lean theorem `iter_add`.
    expect_eq("iter_add", seed, styx_lcg_iter(7, styx_lcg_iter(5, seed)), styx_lcg_iter(12, seed));
  }

  if (g_failures != 0) {
    std::fprintf(stderr, "styx m0: %d mismatch(es)\n", g_failures);
    return EXIT_FAILURE;
  }
  std::printf("styx m0: %zu seeds x %llu steps, C++ == Lean\n", seeds.size(),
              static_cast<unsigned long long>(kSteps));
  return EXIT_SUCCESS;
}
