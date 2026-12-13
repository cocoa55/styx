#include "ring_buffer_harness.hpp"
#include "styx_ffi_bridge.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

namespace rb = styx::ring_buffer;

int g_failures = 0;

void expect(bool ok, const char* what) {
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "styx abi FAILED: %s\n", what);
  }
}

std::vector<std::uint8_t> observe(std::uint64_t h) {
  std::array<std::uint8_t, 64> buf{};
  std::size_t len = buf.size();
  expect(styx_oracle_observe(h, buf.data(), &len) == STYX_OK, "observe ok");
  return {buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(len)};
}

}

int main() try {
  styx_oracle_runtime_init();
  styx_oracle_runtime_init();

  const auto cfg = styx::encode_bytes(rb::Config{1});
  std::uint64_t h = 0;
  expect(styx_oracle_init(cfg.data(), cfg.size(), &h) == STYX_OK, "init ok");
  expect(observe(h) == styx::encode_bytes(rb::Observable{0, 1}), "fresh observe");

  const auto push = styx::encode_bytes(rb::Op{rb::OpPush{7}});
  std::array<std::uint8_t, 16> out{};
  std::size_t len = 1;
  expect(styx_oracle_step(h, push.data(), push.size(), out.data(), &len) == STYX_ERR_BUF_TOO_SMALL,
         "short buffer rejected");
  expect(len == 9, "short buffer reports needed size");
  expect(observe(h) == styx::encode_bytes(rb::Observable{0, 1}), "short buffer leaves state unchanged");

  len = out.size();
  expect(styx_oracle_step(h, push.data(), push.size(), out.data(), &len) == STYX_OK, "push ok");
  expect(std::vector<std::uint8_t>(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(len)) ==
             styx::encode_bytes(rb::spec::Response{0}),
         "push response");
  expect(observe(h) == styx::encode_bytes(rb::Observable{1, 1}), "push observed");

  const std::array<std::uint8_t, 1> bad_op{9};
  len = out.size();
  expect(styx_oracle_step(h, bad_op.data(), bad_op.size(), out.data(), &len) == STYX_ERR_DECODE, "bad op");
  expect(observe(h) == styx::encode_bytes(rb::Observable{1, 1}), "bad op leaves state unchanged");

  len = out.size();
  expect(styx_oracle_step(h, push.data(), push.size(), out.data(), &len) == STYX_OK, "full push ok");
  expect(std::vector<std::uint8_t>(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(len)) ==
             styx::encode_bytes(rb::spec::Response{std::unexpect, rb::RingBufferError::full}),
         "full response");

  const std::uint64_t stale = h;
  styx_oracle_free(h);
  styx_oracle_free(h);
  len = out.size();
  expect(styx_oracle_step(stale, push.data(), push.size(), out.data(), &len) == STYX_ERR_HANDLE, "stale handle");
  len = out.size();
  expect(styx_oracle_observe(0, out.data(), &len) == STYX_ERR_HANDLE, "null handle");

  std::uint64_t h2 = 0;
  expect(styx_oracle_init(cfg.data(), cfg.size(), &h2) == STYX_OK, "slot reuse");
  expect(h2 != stale, "reused slot gets a new generation");
  styx_oracle_free(h2);

  const auto zero = styx::encode_bytes(rb::Config{0});
  std::uint64_t h3 = 0;
  expect(styx_oracle_init(zero.data(), zero.size(), &h3) == STYX_INIT_REJECTED, "zero capacity rejected");
  expect(observe(h3) == styx::encode_bytes(rb::InitError::zeroCapacity), "rejection carries init error");
  len = out.size();
  expect(styx_oracle_step(h3, push.data(), push.size(), out.data(), &len) == STYX_ERR_HANDLE,
         "rejected handle cannot step");
  styx_oracle_free(h3);

  const std::array<std::uint8_t, 3> short_cfg{1, 2, 3};
  std::uint64_t h4 = 0;
  expect(styx_oracle_init(short_cfg.data(), short_cfg.size(), &h4) == STYX_ERR_DECODE, "bad config");

  std::vector<std::uint64_t> many;
  for (int i = 0; i < 100; ++i) {
    std::uint64_t hi = 0;
    expect(styx_oracle_init(cfg.data(), cfg.size(), &hi) == STYX_OK, "bulk init");
    many.push_back(hi);
  }
  for (const auto hi : many) styx_oracle_free(hi);

  if (g_failures != 0) {
    std::fprintf(stderr, "styx abi: %d failure(s)\n", g_failures);
    return EXIT_FAILURE;
  }
  std::printf("styx abi: transactional C ABI behaves as specified\n");
  return EXIT_SUCCESS;
} catch (...) {
  return EXIT_FAILURE;
}
