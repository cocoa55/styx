#include "allocator_harness.hpp"
#include "styx_ffi_bridge.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

namespace al = styx::allocator;

int g_failures = 0;

void expect(bool ok, const char* what) {
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "styx allocator abi FAILED: %s\n", what);
  }
}

std::vector<std::uint8_t> build_hist(std::uint32_t second_addr) {
  std::vector<std::uint8_t> buf;
  styx::Codec<al::Config>::encode(buf, al::Config{64});
  buf.push_back(0);
  styx::Codec<al::Observable>::encode(buf, al::Observable{0, 0});
  styx::Codec<std::uint32_t>::encode(buf, 2);
  styx::Codec<std::uint32_t>::encode(buf, 1);
  styx::Codec<std::uint64_t>::encode(buf, 0);
  styx::Codec<std::uint64_t>::encode(buf, 10);
  styx::Codec<al::Op>::encode(buf, al::Op{al::OpAlloc{16, 8}});
  styx::Codec<al::spec::Response>::encode(buf, al::spec::Response{0});
  styx::Codec<std::uint32_t>::encode(buf, 1);
  styx::Codec<std::uint64_t>::encode(buf, 0);
  styx::Codec<std::uint64_t>::encode(buf, 10);
  styx::Codec<al::Op>::encode(buf, al::Op{al::OpAlloc{16, 8}});
  styx::Codec<al::spec::Response>::encode(buf, al::spec::Response{second_addr});
  styx::Codec<al::Observable>::encode(buf, al::Observable{2, 32});
  return buf;
}

}

int main() try {
  styx_oracle_runtime_init();
  std::array<std::uint8_t, 256> out{};
  const auto ok_hist = build_hist(16);
  std::size_t len = out.size();
  expect(styx_oracle_linearize(ok_hist.data(), ok_hist.size(), 10000, out.data(), &len) == STYX_OK && len == 21 &&
             out[0] == 0,
         "relational linearize valid disjoint allocations");
  {
    styx::ByteCursor cur(std::span<const std::uint8_t>(out.data() + 1, len - 1));
    const auto wlen = styx::Codec<std::uint32_t>::decode(cur);
    const auto t0 = styx::Codec<std::uint32_t>::decode(cur);
    const auto s0 = styx::Codec<std::uint32_t>::decode(cur);
    const auto t1 = styx::Codec<std::uint32_t>::decode(cur);
    const auto s1 = styx::Codec<std::uint32_t>::decode(cur);
    expect(wlen.has_value() && *wlen == 2 && t0.has_value() && s0.has_value() && t1.has_value() && s1.has_value() &&
               *t0 == 0 && *s0 == 0 && *t1 == 1 && *s1 == 0 && cur.at_end(),
           "relational witness refs match");
  }
  const auto bad_hist = build_hist(8);
  len = out.size();
  expect(styx_oracle_linearize(bad_hist.data(), bad_hist.size(), 10000, out.data(), &len) == STYX_OK && len > 2 &&
             out[0] == 1 && out[1] == 4,
         "relational linearize rejects overlapping allocations");
  {
    styx::ByteCursor cur(std::span<const std::uint8_t>(out.data() + 2, len - 2));
    const auto plen = styx::Codec<std::uint32_t>::decode(cur);
    const auto ptid = styx::Codec<std::uint32_t>::decode(cur);
    const auto pseq = styx::Codec<std::uint32_t>::decode(cur);
    const auto obs = styx::Codec<al::Observable>::decode(cur);
    const auto rlen = styx::Codec<std::uint32_t>::decode(cur);
    const auto rtid = styx::Codec<std::uint32_t>::decode(cur);
    const auto rseq = styx::Codec<std::uint32_t>::decode(cur);
    const auto rop = styx::Codec<al::Op>::decode(cur);
    const auto ract = styx::Codec<al::spec::Response>::decode(cur);
    const auto rexp = styx::Codec<std::optional<al::spec::Response>>::decode(cur);
    expect(plen.has_value() && *plen == 1 && ptid.has_value() && *ptid == 0 && pseq.has_value() && *pseq == 0,
           "relational prefix matches");
    expect(obs.has_value() && *obs == al::Observable{1, 16}, "relational obsAtPrefix matches");
    expect(rlen.has_value() && *rlen == 1 && rtid.has_value() && *rtid == 1 && rseq.has_value() && *rseq == 0,
           "relational ready ref matches");
    expect(rop.has_value() && *rop == al::Op{al::OpAlloc{16, 8}}, "relational ready op matches");
    expect(ract.has_value() && *ract == al::spec::Response{8}, "relational ready actual matches");
    expect(rexp.has_value() && !rexp->has_value() && cur.at_end(), "relational ready expected is none");
  }
  if (g_failures != 0) {
    std::fprintf(stderr, "styx allocator abi: %d failure(s)\n", g_failures);
    return EXIT_FAILURE;
  }
  std::printf("styx allocator abi: relational linearize ABI behaves as specified\n");
  return EXIT_SUCCESS;
} catch (...) {
  return EXIT_FAILURE;
}
