#include "allocator_harness.hpp"
#include "styx_check.hpp"
#include "styx_ffi_bridge.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string_view>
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
  expect(styx::check::kDeadlock == 6, "kDeadlock exit code is 6");
  expect(!styx::check::is_in_process_shrinkable(styx::check::kDeadlock), "kDeadlock is not in-process shrinkable");
  expect(std::string_view(styx::check::verdict_name(styx::check::kDeadlock)) == "deadlock or hang",
         "kDeadlock verdict name matches");
  expect(styx::check::kUnknown == 7, "kUnknown exit code is 7");
  expect(!styx::check::is_in_process_shrinkable(styx::check::kUnknown), "kUnknown is not in-process shrinkable");
  expect(std::string_view(styx::check::verdict_name(styx::check::kUnknown)) == "linearizability step budget exhausted",
         "kUnknown verdict name matches");
  {
    styx::check::LinearizeCallResult<al::Harness> bad_tag2;
    bad_tag2.status = STYX_OK;
    bad_tag2.verdict_tag = 2U;
    bad_tag2.payload = {2};
    styx::check::ConcurrentOutcome<al::Harness> out_bad;
    styx::check::apply_linearize_result(out_bad, bad_tag2);
    expect(out_bad.code == styx::check::kOracleError && !out_bad.unknown && !out_bad.unknown_detail.has_value(),
           "apply_linearize_result rejects malformed tag-2 payload");
  }
  len = out.size();
  expect(styx_oracle_linearize(ok_hist.data(), ok_hist.size(), 1, out.data(), &len) == STYX_OK && len > 1 &&
             out[0] == 2,
         "relational linearize returns unknown at max_steps=1");
  {
    const auto span = std::span<const std::uint8_t>(out.data(), len);
    const auto unk = styx::check::decode_unknown_detail<al::Harness>(span);
    expect(unk.has_value() && unk->max_steps == 1 && unk->steps_executed == 1 && unk->total_ops == 2 &&
               unk->states_visited == 1 && unk->has_state_eq && unk->has_state_hash && unk->best_prefix.size() == 1 &&
               unk->best_prefix[0].tid == 0 && unk->best_prefix[0].seq == 0 &&
               unk->obs_at_prefix == al::Observable{1, 16},
           "decode_unknown_detail decodes all fields");
    expect(!styx::check::decode_unknown_detail<al::Harness>(span.subspan(0, len - 1)).has_value(),
           "decode_unknown_detail rejects truncated payload");
    std::vector<std::uint8_t> with_trailing(span.begin(), span.end());
    with_trailing.push_back(0);
    expect(!styx::check::decode_unknown_detail<al::Harness>(with_trailing).has_value(),
           "decode_unknown_detail rejects trailing bytes");
    if (unk) {
      expect(styx::check::format_op_refs(unk->best_prefix) == "T0#0", "format_op_refs formats prefix");
      expect(styx::check::format_op_refs({}) == "(empty)", "format_op_refs formats empty");
      auto d00 = *unk;
      d00.has_state_eq = false;
      d00.has_state_hash = false;
      expect(styx::check::memoization_status(d00).find("add deriving BEq, Hashable to State") != std::string::npos,
             "memoization_status handles !eq !hash");
      auto d01 = *unk;
      d01.has_state_eq = false;
      d01.has_state_hash = true;
      expect(styx::check::memoization_status(d01).find("add deriving BEq to State") != std::string::npos,
             "memoization_status handles !eq hash");
      auto d10 = *unk;
      d10.has_state_eq = true;
      d10.has_state_hash = false;
      expect(styx::check::memoization_status(d10) ==
                 "WEAK HASH (State has BEq but lacks Hashable — falling back to observe() hash; add deriving "
                 "Hashable to State) (1 distinct (pos, state) state(s) visited)",
             "memoization_status handles eq !hash");
      expect(styx::check::memoization_status(*unk) == "enabled (1 distinct (pos, state) state(s) visited)",
             "memoization_status handles eq hash");
    }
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
