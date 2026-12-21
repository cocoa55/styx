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

  const auto append_u32 = [](std::vector<std::uint8_t>& b, std::uint32_t v) {
    styx::Codec<std::uint32_t>::encode(b, v);
  };
  const auto append_u64 = [](std::vector<std::uint8_t>& b, std::uint64_t v) {
    styx::Codec<std::uint64_t>::encode(b, v);
  };
  const auto build_rb_hist = [&](bool bad_fifo, bool bad_ts) {
    std::vector<std::uint8_t> buf;
    styx::Codec<rb::Config>::encode(buf, rb::Config{2});
    buf.push_back(0);
    styx::Codec<rb::Observable>::encode(buf, rb::Observable{0, 2});
    append_u32(buf, 2);
    append_u32(buf, 2);
    append_u64(buf, bad_ts ? 10 : 0);
    append_u64(buf, 5);
    styx::Codec<rb::Op>::encode(buf, rb::Op{rb::OpPush{11}});
    styx::Codec<rb::spec::Response>::encode(buf, rb::spec::Response{0});
    append_u64(buf, 6);
    append_u64(buf, 10);
    styx::Codec<rb::Op>::encode(buf, rb::Op{rb::OpPush{22}});
    styx::Codec<rb::spec::Response>::encode(buf, rb::spec::Response{0});
    append_u32(buf, 2);
    append_u64(buf, 12);
    append_u64(buf, 15);
    styx::Codec<rb::Op>::encode(buf, rb::Op{rb::OpPop{}});
    styx::Codec<rb::spec::Response>::encode(buf, rb::spec::Response{bad_fifo ? 22 : 11});
    append_u64(buf, 16);
    append_u64(buf, 20);
    styx::Codec<rb::Op>::encode(buf, rb::Op{rb::OpPop{}});
    styx::Codec<rb::spec::Response>::encode(buf, rb::spec::Response{bad_fifo ? 11 : 22});
    styx::Codec<rb::Observable>::encode(buf, rb::Observable{0, 2});
    return buf;
  };

  const auto hist_ok = build_rb_hist(false, false);
  const auto hist_bad = build_rb_hist(true, false);
  const auto hist_malformed = build_rb_hist(false, true);
  std::vector<std::uint8_t> hist_rejected;
  styx::Codec<rb::Config>::encode(hist_rejected, rb::Config{0});
  hist_rejected.push_back(1);
  styx::Codec<rb::InitError>::encode(hist_rejected, rb::InitError::zeroCapacity);

  std::array<std::uint8_t, 512> lin_out{};
  len = lin_out.size();
  expect(styx_oracle_linearize(hist_ok.data(), hist_ok.size(), 10000, lin_out.data(), &len) == STYX_OK && len == 37 &&
             lin_out[0] == 0,
         "linearize valid history returns witness");
  {
    styx::ByteCursor cur(std::span<const std::uint8_t>(lin_out.data() + 1, len - 1));
    const auto wlen = styx::Codec<std::uint32_t>::decode(cur);
    expect(wlen.has_value() && *wlen == 4, "valid witness has 4 op refs");
    const std::array<std::pair<std::uint32_t, std::uint32_t>, 4> expected_refs{{{0, 0}, {0, 1}, {1, 0}, {1, 1}}};
    for (const auto& [etid, eseq] : expected_refs) {
      const auto tid = styx::Codec<std::uint32_t>::decode(cur);
      const auto seq = styx::Codec<std::uint32_t>::decode(cur);
      expect(tid.has_value() && seq.has_value() && *tid == etid && *seq == eseq, "witness op ref matches");
    }
    expect(cur.at_end(), "witness buffer consumed completely");
  }
  len = lin_out.size();
  expect(styx_oracle_linearize(hist_rejected.data(), hist_rejected.size(), 10000, lin_out.data(), &len) == STYX_OK &&
             len == 5 && lin_out[0] == 0,
         "linearize rejected history returns empty witness");
  len = lin_out.size();
  expect(styx_oracle_linearize(hist_bad.data(), hist_bad.size(), 10000, lin_out.data(), &len) == STYX_OK && len > 2 &&
             lin_out[0] == 1 && lin_out[1] == 4,
         "linearize non-linearizable history returns stuckAtFrontier payload");
  {
    styx::ByteCursor cur(std::span<const std::uint8_t>(lin_out.data() + 2, len - 2));
    const auto plen = styx::Codec<std::uint32_t>::decode(cur);
    expect(plen.has_value() && *plen == 2, "stuckAtFrontier prefix has 2 ops");
    for (std::uint32_t i = 0; i < 2; ++i) {
      const auto tid = styx::Codec<std::uint32_t>::decode(cur);
      const auto seq = styx::Codec<std::uint32_t>::decode(cur);
      expect(tid.has_value() && seq.has_value() && *tid == 0 && *seq == i, "prefix ref matches");
    }
    const auto obs = styx::Codec<rb::Observable>::decode(cur);
    expect(obs.has_value() && *obs == rb::Observable{2, 2}, "stuckAtFrontier obsAtPrefix matches");
    const auto rlen = styx::Codec<std::uint32_t>::decode(cur);
    expect(rlen.has_value() && *rlen == 1, "stuckAtFrontier has 1 ready failure");
    const auto rtid = styx::Codec<std::uint32_t>::decode(cur);
    const auto rseq = styx::Codec<std::uint32_t>::decode(cur);
    const auto rop = styx::Codec<rb::Op>::decode(cur);
    const auto ract = styx::Codec<rb::spec::Response>::decode(cur);
    const auto rexp = styx::Codec<std::optional<rb::spec::Response>>::decode(cur);
    expect(rtid.has_value() && *rtid == 1 && rseq.has_value() && *rseq == 0, "ready failure ref matches");
    expect(rop.has_value() && *rop == rb::Op{rb::OpPop{}}, "ready failure op matches");
    expect(ract.has_value() && *ract == rb::spec::Response{22}, "ready failure actual matches");
    expect(rexp.has_value() && rexp->has_value() && **rexp == rb::spec::Response{11}, "ready failure expected matches");
    expect(cur.at_end(), "stuckAtFrontier buffer consumed completely");
  }
  {
    std::vector<std::uint8_t> hist_quiescent;
    styx::Codec<rb::Config>::encode(hist_quiescent, rb::Config{2});
    hist_quiescent.push_back(0);
    styx::Codec<rb::Observable>::encode(hist_quiescent, rb::Observable{0, 2});
    append_u32(hist_quiescent, 1);
    append_u32(hist_quiescent, 1);
    append_u64(hist_quiescent, 0);
    append_u64(hist_quiescent, 5);
    styx::Codec<rb::Op>::encode(hist_quiescent, rb::Op{rb::OpPush{11}});
    styx::Codec<rb::spec::Response>::encode(hist_quiescent, rb::spec::Response{0});
    styx::Codec<rb::Observable>::encode(hist_quiescent, rb::Observable{0, 2});
    len = lin_out.size();
    expect(styx_oracle_linearize(hist_quiescent.data(), hist_quiescent.size(), 10000, lin_out.data(), &len) ==
                   STYX_OK &&
               len > 2 && lin_out[0] == 1 && lin_out[1] == 5,
           "linearize reports quiescentObserveMismatch");
    styx::ByteCursor cur(std::span<const std::uint8_t>(lin_out.data() + 2, len - 2));
    const auto wlen = styx::Codec<std::uint32_t>::decode(cur);
    const auto tid = styx::Codec<std::uint32_t>::decode(cur);
    const auto seq = styx::Codec<std::uint32_t>::decode(cur);
    const auto exp_obs = styx::Codec<rb::Observable>::decode(cur);
    const auto act_obs = styx::Codec<rb::Observable>::decode(cur);
    expect(wlen.has_value() && *wlen == 1 && tid.has_value() && *tid == 0 && seq.has_value() && *seq == 0,
           "quiescentObserveMismatch witness matches");
    expect(exp_obs.has_value() && *exp_obs == rb::Observable{1, 2}, "quiescent expectedObs matches");
    expect(act_obs.has_value() && *act_obs == rb::Observable{0, 2} && cur.at_end(), "quiescent actualObs matches");
  }
  {
    std::vector<std::uint8_t> hist_exp_rej;
    styx::Codec<rb::Config>::encode(hist_exp_rej, rb::Config{0});
    hist_exp_rej.push_back(0);
    styx::Codec<rb::Observable>::encode(hist_exp_rej, rb::Observable{0, 0});
    append_u32(hist_exp_rej, 0);
    styx::Codec<rb::Observable>::encode(hist_exp_rej, rb::Observable{0, 0});
    len = lin_out.size();
    expect(styx_oracle_linearize(hist_exp_rej.data(), hist_exp_rej.size(), 10000, lin_out.data(), &len) == STYX_OK &&
               len > 2 && lin_out[0] == 1 && lin_out[1] == 1,
           "linearize reports initExpectedReject");
    styx::ByteCursor cur(std::span<const std::uint8_t>(lin_out.data() + 2, len - 2));
    const auto se = styx::Codec<rb::InitError>::decode(cur);
    const auto io = styx::Codec<rb::Observable>::decode(cur);
    expect(se.has_value() && *se == rb::InitError::zeroCapacity && io.has_value() && *io == rb::Observable{0, 0} &&
               cur.at_end(),
           "initExpectedReject payload matches");
  }
  {
    std::vector<std::uint8_t> hist_unexp_rej;
    styx::Codec<rb::Config>::encode(hist_unexp_rej, rb::Config{2});
    hist_unexp_rej.push_back(1);
    styx::Codec<rb::InitError>::encode(hist_unexp_rej, rb::InitError::zeroCapacity);
    len = lin_out.size();
    expect(styx_oracle_linearize(hist_unexp_rej.data(), hist_unexp_rej.size(), 10000, lin_out.data(), &len) ==
                   STYX_OK &&
               len > 2 && lin_out[0] == 1 && lin_out[1] == 2,
           "linearize reports initUnexpectedReject");
    styx::ByteCursor cur(std::span<const std::uint8_t>(lin_out.data() + 2, len - 2));
    const auto so = styx::Codec<rb::Observable>::decode(cur);
    const auto ie = styx::Codec<rb::InitError>::decode(cur);
    expect(so.has_value() && *so == rb::Observable{0, 2} && ie.has_value() && *ie == rb::InitError::zeroCapacity &&
               cur.at_end(),
           "initUnexpectedReject payload matches");
  }
  {
    std::vector<std::uint8_t> hist_init_obs;
    styx::Codec<rb::Config>::encode(hist_init_obs, rb::Config{2});
    hist_init_obs.push_back(0);
    styx::Codec<rb::Observable>::encode(hist_init_obs, rb::Observable{1, 2});
    append_u32(hist_init_obs, 0);
    styx::Codec<rb::Observable>::encode(hist_init_obs, rb::Observable{1, 2});
    len = lin_out.size();
    expect(styx_oracle_linearize(hist_init_obs.data(), hist_init_obs.size(), 10000, lin_out.data(), &len) == STYX_OK &&
               len > 2 && lin_out[0] == 1 && lin_out[1] == 3,
           "linearize reports initObsMismatch");
    styx::ByteCursor cur(std::span<const std::uint8_t>(lin_out.data() + 2, len - 2));
    const auto so = styx::Codec<rb::Observable>::decode(cur);
    const auto io = styx::Codec<rb::Observable>::decode(cur);
    expect(so.has_value() && *so == rb::Observable{0, 2} && io.has_value() && *io == rb::Observable{1, 2} &&
               cur.at_end(),
           "initObsMismatch payload matches");
  }
  len = lin_out.size();
  expect(styx_oracle_linearize(hist_ok.data(), hist_ok.size(), 1, lin_out.data(), &len) == STYX_OK && len > 39 &&
             lin_out[0] == 2,
         "linearize fuel exhausted returns unknown");
  {
    styx::ByteCursor cur(std::span<const std::uint8_t>(lin_out.data() + 1, len - 1));
    const auto u_max = styx::Codec<std::uint64_t>::decode(cur);
    const auto u_exec = styx::Codec<std::uint64_t>::decode(cur);
    const auto u_vis = styx::Codec<std::uint64_t>::decode(cur);
    const auto u_tot = styx::Codec<std::uint64_t>::decode(cur);
    const auto u_eq = styx::Codec<bool>::decode(cur);
    const auto u_hash = styx::Codec<bool>::decode(cur);
    const auto u_plen = styx::Codec<std::uint32_t>::decode(cur);
    const auto u_ptid = styx::Codec<std::uint32_t>::decode(cur);
    const auto u_pseq = styx::Codec<std::uint32_t>::decode(cur);
    const auto u_obs = styx::Codec<rb::Observable>::decode(cur);
    expect(u_max.has_value() && *u_max == 1 && u_exec.has_value() && *u_exec == 1 && u_vis.has_value() && *u_vis == 1 &&
               u_tot.has_value() && *u_tot == 4,
           "unknown detail counts match");
    expect(u_eq.has_value() && *u_eq && u_hash.has_value() && *u_hash, "unknown detail memoization flags match");
    expect(u_plen.has_value() && *u_plen == 1 && u_ptid.has_value() && *u_ptid == 0 && u_pseq.has_value() &&
               *u_pseq == 0 && u_obs.has_value() && *u_obs == rb::Observable{1, 2} && cur.at_end(),
           "unknown detail prefix and obsAtPrefix match");
  }
  len = lin_out.size();
  expect(styx_oracle_linearize(hist_malformed.data(), hist_malformed.size(), 10000, lin_out.data(), &len) == STYX_OK &&
             len > 5 && lin_out[0] == 3,
         "linearize malformed timestamps returns reason");
  {
    styx::ByteCursor cur(std::span<const std::uint8_t>(lin_out.data() + 1, len - 1));
    const auto reason = styx::Codec<std::string>::decode(cur);
    expect(reason.has_value() && !reason->empty() && cur.at_end(), "malformed reason decodes cleanly");
  }
  len = 0;
  expect(styx_oracle_linearize(hist_ok.data(), hist_ok.size(), 10000, nullptr, &len) == STYX_ERR_BUF_TOO_SMALL &&
             len == 37,
         "linearize zero buffer reports needed size");
  len = 2;
  expect(styx_oracle_linearize(hist_ok.data(), hist_ok.size(), 10000, lin_out.data(), &len) == STYX_ERR_BUF_TOO_SMALL &&
             len == 37,
         "linearize undersized non-zero buffer reports needed size");
  std::vector<std::uint8_t> hist_trailing = hist_ok;
  hist_trailing.push_back(0);
  len = lin_out.size();
  expect(styx_oracle_linearize(hist_trailing.data(), hist_trailing.size(), 10000, lin_out.data(), &len) ==
             STYX_ERR_DECODE,
         "linearize rejects trailing bytes");
  len = lin_out.size();
  expect(styx_oracle_linearize(nullptr, 0, 10000, lin_out.data(), &len) == STYX_ERR_DECODE, "linearize empty input");
  len = lin_out.size();
  expect(styx_oracle_linearize(nullptr, 4, 10000, lin_out.data(), &len) == STYX_ERR_INTERNAL,
         "linearize null hist nonzero len");
  expect(styx_oracle_linearize(hist_ok.data(), hist_ok.size(), 10000, lin_out.data(), nullptr) == STYX_ERR_INTERNAL,
         "linearize null out_len");
  expect(styx_oracle_linearize(nullptr, 0, 10000, lin_out.data(), nullptr) == STYX_ERR_INTERNAL,
         "linearize null out_len checked before decode");
  len = 1;
  expect(styx_oracle_linearize(hist_ok.data(), hist_ok.size(), 10000, nullptr, &len) == STYX_ERR_INTERNAL,
         "linearize null out with nonzero len");

  if (g_failures != 0) {
    std::fprintf(stderr, "styx abi: %d failure(s)\n", g_failures);
    return EXIT_FAILURE;
  }
  std::printf("styx abi: transactional C ABI behaves as specified\n");
  return EXIT_SUCCESS;
} catch (...) {
  return EXIT_FAILURE;
}
