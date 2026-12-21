#pragma once

#include "styx_sched.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace styx::check {

inline constexpr int kTsanRace = 76;

inline void cpu_pause() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
  __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(_M_ARM64)
  asm volatile("yield" ::: "memory");
#else
  std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

class SpinBarrier {
 public:
  explicit SpinBarrier(std::size_t parties) noexcept : parties_(parties) {}
  SpinBarrier(const SpinBarrier&) = delete;
  SpinBarrier& operator=(const SpinBarrier&) = delete;

  void arrive_and_wait() noexcept {
    if (parties_ <= 1) return;
    const std::size_t gen = generation_.load(std::memory_order_acquire);
    if (arrived_.fetch_add(1, std::memory_order_acq_rel) + 1 == parties_) {
      arrived_.store(0, std::memory_order_relaxed);
      generation_.store(gen + 1, std::memory_order_release);
    } else {
      std::size_t spins = 0;
      std::size_t yields = 0;
      while (generation_.load(std::memory_order_acquire) == gen) {
        if (spins < 64) {
          ++spins;
          cpu_pause();
        } else if (yields < 64) {
          ++yields;
          std::this_thread::yield();
        } else {
          std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
      }
    }
  }

 private:
  std::size_t parties_;
  std::atomic<std::size_t> arrived_{0};
  std::atomic<std::size_t> generation_{0};
};

template <class Impl, class Op>
[[nodiscard]] bool impl_allows_op(std::size_t tid, std::size_t num_threads, const Op& op) {
  if constexpr (requires { { Impl::allows_op(tid, num_threads, op) } -> std::same_as<bool>; }) {
    return Impl::allows_op(tid, num_threads, op);
  }
  return true;
}

enum class SchedMode : std::uint8_t { Contention = 0, PctPriority = 1, FuzzPctDelay = 2 };

enum class SchedPolicy : std::uint8_t { Portfolio = 0, Pct = 1, Contention = 2 };

struct SchedulePlan {
  SchedMode mode = SchedMode::Contention;
  std::vector<std::uint8_t> init_priority;
  std::vector<std::uint32_t> change_points;
};

template <class H>
struct ConcurrentWorkload {
  std::uint64_t burst_seed = 0;
  typename H::Config config{};
  std::vector<std::vector<typename H::Op>> threads;
  SchedulePlan sched{};

  [[nodiscard]] std::size_t total_ops() const noexcept {
    std::size_t total = 0;
    for (const auto& t : threads) total += t.size();
    return total;
  }
};

template <class R>
[[nodiscard]] SchedulePlan make_schedule_plan(R& rng, std::size_t num_threads, std::size_t total_ops,
                                              SchedPolicy policy, std::uint8_t max_depth,
                                              std::size_t max_observed_points = 0) {
  SchedulePlan plan;
  if (policy == SchedPolicy::Pct) {
    plan.mode = SchedMode::PctPriority;
  } else if (policy == SchedPolicy::Contention) {
    plan.mode = SchedMode::Contention;
  } else {
    const std::uint64_t pick = rng.next_u64() % 4U;
    if (pick < 2U) {
      plan.mode = SchedMode::PctPriority;
    } else if (pick == 2U) {
      plan.mode = SchedMode::FuzzPctDelay;
    } else {
      plan.mode = SchedMode::Contention;
    }
  }
  if (plan.mode == SchedMode::Contention) return plan;

  plan.init_priority.resize(num_threads);
  for (std::size_t i = 0; i < num_threads; ++i) {
    plan.init_priority[i] = static_cast<std::uint8_t>(i);
  }
  for (std::size_t i = num_threads; i > 1U; --i) {
    const std::size_t j = static_cast<std::size_t>(rng.next_u64() % i);
    std::swap(plan.init_priority[i - 1U], plan.init_priority[j]);
  }

  const std::size_t max_points =
      max_observed_points > 0U ? std::max(max_observed_points, total_ops)
                               : std::max<std::size_t>(total_ops * 2U, num_threads * 2U);
  const std::uint8_t chosen_d =
      max_depth == 0U
          ? std::uint8_t{0}
          : static_cast<std::uint8_t>(
                1U + (rng.next_u64() % static_cast<std::uint64_t>(std::max<std::uint8_t>(1U, max_depth))));
  const std::size_t count = std::min<std::size_t>({static_cast<std::size_t>(chosen_d), max_points, 64U});
  if (count > 0U) {
    plan.change_points.reserve(count);
    for (std::size_t i = max_points - count; i < max_points; ++i) {
      const auto t = static_cast<std::uint32_t>(rng.next_u64() % (i + 1U));
      if (std::find(plan.change_points.begin(), plan.change_points.end(), t) == plan.change_points.end()) {
        plan.change_points.push_back(t);
      } else {
        plan.change_points.push_back(static_cast<std::uint32_t>(i));
      }
    }
    std::sort(plan.change_points.begin(), plan.change_points.end());
  }
  return plan;
}

template <class H>
[[nodiscard]] Bytes encode_workload(const ConcurrentWorkload<H>& w) {
  Bytes out;
  append(out, w.burst_seed);
  append(out, w.config);
  append(out, static_cast<std::uint32_t>(w.threads.size()));
  for (const auto& ops : w.threads) {
    append(out, static_cast<std::uint32_t>(ops.size()));
    for (const auto& op : ops) append(out, op);
  }
  append(out, static_cast<std::uint8_t>(w.sched.mode));
  append(out, static_cast<std::uint32_t>(w.sched.init_priority.size()));
  for (const std::uint8_t p : w.sched.init_priority) append(out, p);
  append(out, static_cast<std::uint32_t>(w.sched.change_points.size()));
  for (const std::uint32_t cp : w.sched.change_points) append(out, cp);
  return out;
}

template <class H>
[[nodiscard]] std::optional<ConcurrentWorkload<H>> decode_workload(std::span<const std::uint8_t> bytes) {
  ByteCursor in(bytes);
  const auto seed = Codec<std::uint64_t>::decode(in);
  if (!seed) return std::nullopt;
  const auto cfg = Codec<typename H::Config>::decode(in);
  if (!cfg) return std::nullopt;
  const auto n_threads = Codec<std::uint32_t>::decode(in);
  if (!n_threads || *n_threads == 0 || *n_threads > 64) return std::nullopt;
  ConcurrentWorkload<H> w;
  w.burst_seed = *seed;
  w.config = *cfg;
  w.threads.resize(*n_threads);
  for (std::uint32_t t = 0; t < *n_threads; ++t) {
    const auto cnt = Codec<std::uint32_t>::decode(in);
    if (!cnt || *cnt > 100000) return std::nullopt;
    w.threads[t].reserve(*cnt);
    for (std::uint32_t i = 0; i < *cnt; ++i) {
      const auto op = Codec<typename H::Op>::decode(in);
      if (!op) return std::nullopt;
      w.threads[t].push_back(*op);
    }
  }
  const auto mode_raw = Codec<std::uint8_t>::decode(in);
  if (!mode_raw || *mode_raw > 2U) return std::nullopt;
  w.sched.mode = static_cast<SchedMode>(*mode_raw);
  const auto prio_len = Codec<std::uint32_t>::decode(in);
  if (!prio_len || (*prio_len != 0U && *prio_len != *n_threads)) return std::nullopt;
  w.sched.init_priority.reserve(*prio_len);
  std::array<bool, 64> seen{};
  for (std::uint32_t i = 0; i < *prio_len; ++i) {
    const auto p = Codec<std::uint8_t>::decode(in);
    if (!p || *p >= *n_threads || seen[*p]) return std::nullopt;
    seen[*p] = true;
    w.sched.init_priority.push_back(*p);
  }
  const auto cp_len = Codec<std::uint32_t>::decode(in);
  if (!cp_len || *cp_len > 64U) return std::nullopt;
  w.sched.change_points.reserve(*cp_len);
  for (std::uint32_t i = 0; i < *cp_len; ++i) {
    const auto cp = Codec<std::uint32_t>::decode(in);
    if (!cp || (!w.sched.change_points.empty() && *cp <= w.sched.change_points.back())) return std::nullopt;
    w.sched.change_points.push_back(*cp);
  }
  if (!in.at_end()) return std::nullopt;
  return w;
}

template <class H, class Impl, class R>
[[nodiscard]] std::optional<ConcurrentWorkload<H>> arbitrary_workload(R& rng, std::size_t num_threads,
                                                                      std::size_t max_ops,
                                                                      SchedPolicy policy = SchedPolicy::Portfolio,
                                                                      std::uint8_t max_depth = 3U,
                                                                      std::size_t max_observed_points = 0) {
  if constexpr (requires(R& r) { r.reset_pool(); }) rng.reset_pool();
  ConcurrentWorkload<H> w;
  w.burst_seed = rng.next_u64();
  w.config = Codec<typename H::Config>::arbitrary(rng);
  w.threads.resize(num_threads);
  std::vector<std::size_t> active_tids;
  active_tids.reserve(num_threads);
  for (std::size_t t = 0; t < num_threads; ++t) {
    bool found = false;
    for (std::size_t tries = 0; tries < 512; ++tries) {
      const auto probe = Codec<typename H::Op>::arbitrary(rng);
      if (impl_allows_op<Impl>(t, num_threads, probe)) {
        found = true;
        break;
      }
    }
    if (found) active_tids.push_back(t);
  }
  if (active_tids.size() < 2) return std::nullopt;
  const std::size_t total = max_ops == 0 ? 0 : static_cast<std::size_t>(rng.next_u64() % (max_ops + 1));
  for (std::size_t i = 0; i < total; ++i) {
    const std::size_t tid = active_tids[static_cast<std::size_t>(rng.next_u64() % active_tids.size())];
    for (std::size_t tries = 0; tries < 512; ++tries) {
      const auto op = Codec<typename H::Op>::arbitrary(rng);
      if (impl_allows_op<Impl>(tid, num_threads, op)) {
        w.threads[tid].push_back(op);
        break;
      }
    }
  }
  w.sched = make_schedule_plan(rng, num_threads, w.total_ops(), policy, max_depth, max_observed_points);
  return w;
}

template <class H>
struct RecordedEvent {
  std::uint64_t inv_ts = 0;
  std::uint64_t ret_ts = 0;
  typename H::Op op{};
  typename H::Response resp{};
};

struct OpRef {
  std::uint32_t tid = 0;
  std::uint32_t seq = 0;
};

template <class H>
struct UnknownDetail {
  std::uint64_t max_steps = 0;
  std::uint64_t steps_executed = 0;
  std::uint64_t states_visited = 0;
  std::uint64_t total_ops = 0;
  bool has_state_eq = false;
  bool has_state_hash = false;
  std::vector<OpRef> best_prefix;
  typename H::Observable obs_at_prefix{};
};

template <class H>
[[nodiscard]] std::optional<UnknownDetail<H>> decode_unknown_detail(std::span<const std::uint8_t> payload) {
  if (payload.empty() || payload[0] != 2U) return std::nullopt;
  ByteCursor in(payload.subspan(1));
  const auto max_steps = Codec<std::uint64_t>::decode(in);
  const auto steps_executed = Codec<std::uint64_t>::decode(in);
  const auto states_visited = Codec<std::uint64_t>::decode(in);
  const auto total_ops = Codec<std::uint64_t>::decode(in);
  const auto has_state_eq = Codec<bool>::decode(in);
  const auto has_state_hash = Codec<bool>::decode(in);
  const auto best_prefix_len = Codec<std::uint32_t>::decode(in);
  if (!max_steps || !steps_executed || !states_visited || !total_ops || !has_state_eq || !has_state_hash ||
      !best_prefix_len || static_cast<std::size_t>(*best_prefix_len) > payload.size() / 8U) {
    return std::nullopt;
  }
  std::vector<OpRef> best_prefix;
  best_prefix.reserve(*best_prefix_len);
  for (std::uint32_t i = 0; i < *best_prefix_len; ++i) {
    const auto tid = Codec<std::uint32_t>::decode(in);
    const auto seq = Codec<std::uint32_t>::decode(in);
    if (!tid || !seq) return std::nullopt;
    best_prefix.push_back(OpRef{*tid, *seq});
  }
  const auto obs_at_prefix = Codec<typename H::Observable>::decode(in);
  if (!obs_at_prefix || !in.at_end()) return std::nullopt;
  return UnknownDetail<H>{*max_steps,     *steps_executed, *states_visited,       *total_ops,
                           *has_state_eq,  *has_state_hash, std::move(best_prefix), *obs_at_prefix};
}

[[nodiscard]] inline std::string format_op_refs(const std::vector<OpRef>& refs) {
  if (refs.empty()) return "(empty)";
  std::string out;
  for (std::size_t i = 0; i < refs.size(); ++i) {
    if (i > 0) out += " -> ";
    out += "T" + std::to_string(refs[i].tid) + "#" + std::to_string(refs[i].seq);
  }
  return out;
}

template <class H>
[[nodiscard]] std::string memoization_status(const UnknownDetail<H>& detail) {
  if (!detail.has_state_eq && !detail.has_state_hash) {
    return "DISABLED (State lacks BEq; linearizability search is unmemoized — add deriving BEq, Hashable to State)";
  }
  if (!detail.has_state_eq) {
    return "DISABLED (State lacks BEq; linearizability search is unmemoized — add deriving BEq to State)";
  }
  if (!detail.has_state_hash) {
    return "WEAK HASH (State has BEq but lacks Hashable — falling back to observe() hash; add deriving Hashable to State) (" +
           std::to_string(detail.states_visited) + " distinct (pos, state) state(s) visited)";
  }
  return "enabled (" + std::to_string(detail.states_visited) + " distinct (pos, state) state(s) visited)";
}

template <class H>
inline void print_unknown_detail(std::FILE* stream, const char* label, const UnknownDetail<H>& detail) {
  const std::string refs = format_op_refs(detail.best_prefix);
  const std::string memo = memoization_status(detail);
  std::fprintf(stream,
               "%s: %llu/%llu step(s) executed, %llu state(s) visited, deepest prefix %zu/%llu op(s): %s, "
               "memoization: %s\n",
               label, static_cast<unsigned long long>(detail.steps_executed),
               static_cast<unsigned long long>(detail.max_steps),
               static_cast<unsigned long long>(detail.states_visited), detail.best_prefix.size(),
               static_cast<unsigned long long>(detail.total_ops), refs.c_str(), memo.c_str());
}

template <class H>
struct LinearizeCallResult {
  std::int32_t status = STYX_OK;
  std::uint8_t verdict_tag = 0;
  Bytes payload;
  std::optional<UnknownDetail<H>> unknown_detail;
};

template <class H>
[[nodiscard]] LinearizeCallResult<H> call_oracle_linearize(const Bytes& history, std::uint64_t max_steps) {
  oracle_runtime_init();
  LinearizeCallResult<H> res;
  res.status = OracleHandle::call(res.payload, [&](std::uint8_t* buf, std::size_t* len) {
    return styx_oracle_linearize(history.data(), history.size(), max_steps, buf, len);
  });
  if (res.status == STYX_OK && !res.payload.empty()) {
    res.verdict_tag = res.payload[0];
    if (res.verdict_tag == 2U) res.unknown_detail = decode_unknown_detail<H>(res.payload);
  }
  return res;
}

template <class H>
struct ConcurrentOutcome {
  int code = kPass;
  bool unknown = false;
  std::uint32_t sched_points_observed = 0;
  Bytes history;
  std::optional<UnknownDetail<H>> unknown_detail;
};

template <class H>
inline void apply_linearize_result(ConcurrentOutcome<H>& out, const LinearizeCallResult<H>& lin) {
  if (lin.status != STYX_OK || lin.payload.empty()) {
    out.code = kOracleError;
    return;
  }
  switch (lin.verdict_tag) {
    case 0U:
      out.code = kPass;
      return;
    case 1U:
      out.code = kMismatch;
      return;
    case 2U:
      out.unknown_detail = lin.unknown_detail;
      if (!out.unknown_detail) {
        out.code = kOracleError;
        return;
      }
      out.unknown = true;
      return;
    default:
      out.code = kOracleError;
      return;
  }
}

inline void apply_jitter(SplitMix64& rng, std::uint32_t skew_shift) noexcept {
  const std::uint64_t r = rng.next_u64();
  if ((r & 31U) == 0U) {
    std::this_thread::yield();
    return;
  }
  const std::uint64_t spins = (r & 63U) << skew_shift;
  for (std::uint64_t i = 0; i < spins; ++i) cpu_pause();
}

struct BurstAllocScope {
  explicit BurstAllocScope(AllocGuardState& st) noexcept : st_(st) {
#if defined(STYX_FORBID_ALLOCS)
    ++st_.depth;
#else
    static_cast<void>(st_);
#endif
  }
  ~BurstAllocScope() noexcept {
#if defined(STYX_FORBID_ALLOCS)
    --st_.depth;
#endif
  }
  BurstAllocScope(const BurstAllocScope&) = delete;
  BurstAllocScope& operator=(const BurstAllocScope&) = delete;

 private:
  AllocGuardState& st_;
};

struct ArtifactSuppressGuard {
  ArtifactSuppressGuard() noexcept : saved_(std::move(g_artifact)) { g_artifact.clear(); }
  ~ArtifactSuppressGuard() noexcept { g_artifact = std::move(saved_); }
  ArtifactSuppressGuard(const ArtifactSuppressGuard&) = delete;
  ArtifactSuppressGuard& operator=(const ArtifactSuppressGuard&) = delete;

 private:
  std::string saved_;
};

enum class MainPhase : std::uint8_t {
  Idle = 0,
  Creating = 1,
  InitInvariants = 2,
  InitObserve = 3,
  Burst = 4,
  FinalInvariants = 5,
  FinalObserve = 6,
  Destroying = 7,
};

enum class WorkerPhase : std::uint8_t {
  Idle = 0,
  PreJitter = 1,
  InStep = 2,
  WaveBarrier = 3,
  Done = 4,
};

[[nodiscard]] inline const char* main_phase_name(MainPhase phase) noexcept {
  switch (phase) {
    case MainPhase::Creating: return "Impl::create";
    case MainPhase::InitInvariants: return "initial check_invariants";
    case MainPhase::InitObserve: return "initial observe";
    case MainPhase::Burst: return "concurrent burst";
    case MainPhase::FinalInvariants: return "final check_invariants";
    case MainPhase::FinalObserve: return "final observe";
    case MainPhase::Destroying: return "impl destructor";
    case MainPhase::Idle:
    default:
      return "idle";
  }
}

class StackLog {
 public:
  void put(std::string_view sv) noexcept {
    const std::size_t avail = buf_.size() - len_;
    const std::size_t n = std::min(avail, sv.size());
    for (std::size_t i = 0; i < n; ++i) buf_[len_ + i] = sv[i];
    len_ += n;
  }

  void put_u64(std::uint64_t v) noexcept {
    std::array<char, 24> tmp{};
    std::size_t n = 0;
    do {
      tmp[n++] = static_cast<char>('0' + (v % 10ULL));
      v /= 10ULL;
    } while (v != 0ULL && n < tmp.size());
    while (n-- > 0 && len_ < buf_.size()) buf_[len_++] = tmp[n];
  }

  void flush_stderr() const noexcept { write_stderr(std::string_view(buf_.data(), len_)); }

 private:
  std::array<char, 4096> buf_{};
  std::size_t len_ = 0;
};

[[nodiscard]] constexpr std::uint64_t pack_worker_status(WorkerPhase phase, std::uint32_t op_idx) noexcept {
  return (static_cast<std::uint64_t>(phase) << 32U) | static_cast<std::uint64_t>(op_idx);
}

template <class H, class Impl>
class WorkerPool {
 public:
  explicit WorkerPool(std::size_t num_threads, std::uint64_t deadlock_timeout_ms = 500)
      : pool_threads_(num_threads),
        timeout_(clamp_timeout(deadlock_timeout_ms)),
        start_barrier_(num_threads + 1),
        end_barrier_(num_threads + 1),
        wave_barrier_(num_threads),
        events_(num_threads),
        worker_forbidden_(num_threads, 0),
        intra_preempts_(num_threads, 0),
        worker_status_(std::make_unique<std::atomic<std::uint64_t>[]>(num_threads)),
        prio_rank_(std::make_unique<std::atomic<std::uint32_t>[]>(num_threads)),
        thread_runnable_(std::make_unique<std::atomic<std::uint8_t>[]>(num_threads)) {
    for (std::size_t tid = 0; tid < num_threads; ++tid) {
      worker_status_[tid].store(pack_worker_status(WorkerPhase::Idle, 0), std::memory_order_relaxed);
      prio_rank_[tid].store(static_cast<std::uint32_t>(tid), std::memory_order_relaxed);
      thread_runnable_[tid].store(0U, std::memory_order_relaxed);
    }
    workers_.reserve(num_threads);
    for (std::size_t tid = 0; tid < num_threads; ++tid) {
      workers_.emplace_back([this, tid] { worker_loop(tid); });
    }
    watchdog_thread_ = std::thread([this] { watchdog_loop(); });
  }

  WorkerPool(const WorkerPool&) = delete;
  WorkerPool& operator=(const WorkerPool&) = delete;

  using HangHandler = void (*)(void*);

  void set_hang_handler(HangHandler handler, void* ctx) noexcept {
    const std::lock_guard<std::mutex> lock(watchdog_mu_);
    hang_handler_ = handler;
    hang_ctx_ = ctx;
  }

  ~WorkerPool() {
    {
      const std::lock_guard<std::mutex> lock(watchdog_mu_);
      watchdog_stop_ = true;
      armed_ = false;
    }
    watchdog_cv_.notify_all();
    if (watchdog_thread_.joinable()) watchdog_thread_.join();
    stop_ = true;
    start_barrier_.arrive_and_wait();
    for (auto& th : workers_) {
      if (th.joinable()) th.join();
    }
  }

  [[nodiscard]] ConcurrentOutcome<H> execute(const ConcurrentWorkload<H>& w, std::uint64_t burst_seed,
                                          std::uint64_t max_steps, const std::string& prewrite_work_path,
                                          bool skip_oracle = false) {
    install_alloc_hook_once();
    ConcurrentOutcome<H> out;
    if (!prewrite_work_path.empty()) {
      ConcurrentWorkload<H> stamped = w;
      stamped.burst_seed = burst_seed;
      write_file(prewrite_work_path, encode_workload(stamped));
    }
    const ArtifactSuppressGuard suppress_artifact;

    const std::size_t active = std::min(pool_threads_, w.threads.size());
    for (std::size_t t = 0; t < pool_threads_; ++t) {
      events_[t].clear();
      worker_forbidden_[t] = 0;
      worker_status_[t].store(pack_worker_status(WorkerPhase::Idle, 0), std::memory_order_relaxed);
    }

    using CreatedResult = decltype(Impl::create(w.config));
    typename H::Observable init_obs{};
    typename H::Observable final_obs{};
    bool init_rejected = false;

    {
      const WatchdogArmGuard arm(*this, w, active);
      std::optional<CreatedResult> created;
      struct DestroyGuard {
        WorkerPool& pool;
        std::optional<CreatedResult>& obj;
        ~DestroyGuard() {
          if (obj.has_value()) {
            pool.transition_phase(MainPhase::Destroying);
            obj.reset();
          }
        }
      };
      const DestroyGuard destroy_guard{*this, created};
      created.emplace(Impl::create(w.config));
      if (!*created) {
        append(out.history, w.config);
        out.history.push_back(1);
        append(out.history, created->error());
        init_rejected = true;
      } else {
        Impl& machine = **created;
        transition_phase(MainPhase::InitInvariants);
        if (!check_whitebox_invariants(std::as_const(machine))) {
          out.code = kInvariantFailed;
          return out;
        }

        transition_phase(MainPhase::InitObserve);
        {
          AllocGuard guard;
          init_obs = std::as_const(machine).observe();
        }
        if (thread_forbidden_allocs() > 0) {
          out.code = kAllocForbidden;
          return out;
        }

        std::size_t max_thread_ops = 0;
        for (std::size_t t = 0; t < active; ++t) {
          events_[t].reserve(w.threads[t].size());
          max_thread_ops = std::max(max_thread_ops, w.threads[t].size());
        }

        active_mode_ = w.sched.mode;
        active_change_points_ = w.sched.change_points;
        sched_step_.store(0U, std::memory_order_relaxed);
        next_low_rank_.store(static_cast<std::uint32_t>(active), std::memory_order_relaxed);
        for (std::size_t t = 0; t < pool_threads_; ++t) {
          intra_preempts_[t] = 0U;
          prio_rank_[t].store(static_cast<std::uint32_t>(t), std::memory_order_relaxed);
          const bool runnable = t < active && !w.threads[t].empty();
          thread_runnable_[t].store(runnable ? std::uint8_t{1} : std::uint8_t{0}, std::memory_order_relaxed);
        }
        if (w.sched.init_priority.size() == active) {
          std::array<bool, 64> seen_prio{};
          bool valid_perm = active <= 64U;
          for (std::size_t rank = 0; rank < active && valid_perm; ++rank) {
            const std::uint8_t tid = w.sched.init_priority[rank];
            if (tid >= active || seen_prio[tid]) {
              valid_perm = false;
            } else {
              seen_prio[tid] = true;
            }
          }
          if (valid_perm) {
            for (std::size_t rank = 0; rank < active; ++rank) {
              prio_rank_[w.sched.init_priority[rank]].store(static_cast<std::uint32_t>(rank),
                                                            std::memory_order_relaxed);
            }
          }
        }

        SplitMix64 sched_rng(burst_seed);
        if (active_mode_ == SchedMode::Contention) {
          const bool multi_wave = (sched_rng.next_u64() % 10U) < 3U && max_thread_ops >= 4;
          wave_size_ = multi_wave ? ((sched_rng.next_u64() & 1U) == 0U ? 4U : 8U) : 0U;
          num_waves_ = multi_wave ? (max_thread_ops + wave_size_ - 1U) / wave_size_ : 0U;
          skew_mode_ = static_cast<std::uint32_t>(sched_rng.next_u64() % 3U);
        } else {
          wave_size_ = 0U;
          num_waves_ = 0U;
          skew_mode_ = 0U;
        }

        machine_ = &machine;
        workload_ = &w;
        active_threads_ = active;
        burst_seed_ = burst_seed;
        t0_ = std::chrono::steady_clock::now();

        transition_phase(MainPhase::Burst);
        start_barrier_.arrive_and_wait();
        end_barrier_.arrive_and_wait();
        out.sched_points_observed = sched_step_.load(std::memory_order_relaxed);

        machine_ = nullptr;
        workload_ = nullptr;

        std::uint64_t total_forbidden = 0;
        for (std::size_t t = 0; t < pool_threads_; ++t) total_forbidden += worker_forbidden_[t];
        if (total_forbidden > 0) {
          out.code = kAllocForbidden;
          return out;
        }

        transition_phase(MainPhase::FinalInvariants);
        if (!check_whitebox_invariants(std::as_const(machine))) {
          out.code = kInvariantFailed;
          return out;
        }

        transition_phase(MainPhase::FinalObserve);
        {
          AllocGuard guard;
          final_obs = std::as_const(machine).observe();
        }
        if (thread_forbidden_allocs() > 0) {
          out.code = kAllocForbidden;
          return out;
        }
      }
    }

    if (skip_oracle) return out;

    if (init_rejected) {
      apply_linearize_result(out, call_oracle_linearize<H>(out.history, max_steps));
      return out;
    }

    Bytes hist;
    append(hist, w.config);
    hist.push_back(0);
    append(hist, init_obs);
    append(hist, static_cast<std::uint32_t>(active));
    for (std::size_t t = 0; t < active; ++t) {
      append(hist, static_cast<std::uint32_t>(events_[t].size()));
      for (const auto& ev : events_[t]) {
        append(hist, ev.inv_ts);
        append(hist, ev.ret_ts);
        append(hist, ev.op);
        append(hist, ev.resp);
      }
    }
    append(hist, final_obs);
    out.history = std::move(hist);

    apply_linearize_result(out, call_oracle_linearize<H>(out.history, max_steps));
    return out;
  }

 private:
  struct WatchdogArmGuard {
    WatchdogArmGuard(WorkerPool& pool, const ConcurrentWorkload<H>& w, std::size_t active) : pool_(pool) {
      pool_.arm_watchdog(w, active);
    }
    ~WatchdogArmGuard() { pool_.disarm_watchdog(); }
    WatchdogArmGuard(const WatchdogArmGuard&) = delete;
    WatchdogArmGuard& operator=(const WatchdogArmGuard&) = delete;

   private:
    WorkerPool& pool_;
  };

  [[nodiscard]] static std::chrono::milliseconds clamp_timeout(std::uint64_t ms) noexcept {
    constexpr auto kCap =
        static_cast<std::uint64_t>(std::numeric_limits<std::chrono::milliseconds::rep>::max() / 16);
    const std::uint64_t clamped = std::clamp<std::uint64_t>(ms, 1ULL, kCap);
    return std::chrono::milliseconds(static_cast<std::chrono::milliseconds::rep>(clamped));
  }

  void transition_phase(MainPhase phase) noexcept {
    main_phase_.store(static_cast<std::uint8_t>(phase), std::memory_order_relaxed);
    progress_seq_.fetch_add(1, std::memory_order_relaxed);
  }

  void arm_watchdog(const ConcurrentWorkload<H>& w, std::size_t active) {
    {
      const std::lock_guard<std::mutex> lock(watchdog_mu_);
      transition_phase(MainPhase::Creating);
      active_workload_ = &w;
      watchdog_active_threads_ = active;
      burst_start_ = std::chrono::steady_clock::now();
      armed_progress_seq_ = progress_seq_.load(std::memory_order_relaxed);
      armed_ = true;
      ++arm_seq_;
    }
    watchdog_cv_.notify_all();
  }

  void disarm_watchdog() {
    {
      const std::lock_guard<std::mutex> lock(watchdog_mu_);
      armed_ = false;
      active_workload_ = nullptr;
      watchdog_active_threads_ = 0;
      main_phase_.store(static_cast<std::uint8_t>(MainPhase::Idle), std::memory_order_relaxed);
    }
    watchdog_cv_.notify_all();
  }

  [[noreturn]] void report_hang_and_exit(std::chrono::steady_clock::time_point now,
                                         std::chrono::steady_clock::time_point burst_start,
                                         std::chrono::steady_clock::time_point last_progress_time) const noexcept {
    if (hang_handler_ != nullptr) {
      try {
        hang_handler_(hang_ctx_);
      } catch (...) {
        std::fputs("styx shrink: out-of-process shrink failed\n", stderr);
      }
    }
    const auto stall_ms = std::max<std::int64_t>(
        0, std::chrono::duration_cast<std::chrono::milliseconds>(now - last_progress_time).count());
    const auto total_ms = std::max<std::int64_t>(
        0, std::chrono::duration_cast<std::chrono::milliseconds>(now - burst_start).count());
    const auto phase = static_cast<MainPhase>(main_phase_.load(std::memory_order_relaxed));
    StackLog log;
    log.put("styx deadlock watchdog: no progress in phase ");
    log.put(main_phase_name(phase));
    log.put(" (stalled ");
    log.put_u64(static_cast<std::uint64_t>(stall_ms));
    log.put(" ms, elapsed ");
    log.put_u64(static_cast<std::uint64_t>(total_ms));
    log.put(" ms, timeout ");
    log.put_u64(static_cast<std::uint64_t>(timeout_.count()));
    log.put(" ms)\n");
    for (std::size_t t = 0; t < pool_threads_; ++t) {
      const std::uint64_t packed = worker_status_[t].load(std::memory_order_relaxed);
      const auto wp = static_cast<WorkerPhase>(packed >> 32U);
      const auto seq = static_cast<std::size_t>(packed & 0xffffffffULL);
      const std::size_t total =
          (active_workload_ != nullptr && t < watchdog_active_threads_ && t < active_workload_->threads.size())
              ? active_workload_->threads[t].size()
              : 0U;
      log.put("  thread ");
      log.put_u64(t);
      log.put(": ");
      if (t >= watchdog_active_threads_ && wp != WorkerPhase::WaveBarrier) {
        log.put("idle\n");
        continue;
      }
      switch (wp) {
        case WorkerPhase::PreJitter:
          log.put("preparing op T");
          log.put_u64(t);
          log.put("#");
          log.put_u64(seq);
          log.put("/");
          log.put_u64(total);
          log.put("\n");
          break;
        case WorkerPhase::InStep:
          log.put("stuck in step");
          if (active_workload_ != nullptr && t < active_workload_->threads.size() && seq < total) {
            if constexpr (requires(const typename H::Op& o) { o.index(); }) {
              log.put("(alt#");
              log.put_u64(active_workload_->threads[t][seq].index());
              log.put(")");
            }
          }
          log.put(" at T");
          log.put_u64(t);
          log.put("#");
          log.put_u64(seq);
          log.put("/");
          log.put_u64(total);
          log.put("\n");
          break;
        case WorkerPhase::WaveBarrier:
          log.put("waiting at wave_barrier (");
          log.put_u64(seq);
          log.put("/");
          log.put_u64(total);
          log.put(")\n");
          break;
        case WorkerPhase::Done:
          log.put("completed ");
          log.put_u64(total);
          log.put("/");
          log.put_u64(total);
          log.put("\n");
          break;
        case WorkerPhase::Idle:
        default:
          log.put("idle\n");
          break;
      }
    }
    log.flush_stderr();
    ::_exit(kDeadlock);
  }

  void watchdog_loop() {
    std::unique_lock<std::mutex> lock(watchdog_mu_);
    while (!watchdog_stop_) {
      if (!armed_) {
        watchdog_cv_.wait(lock, [this] { return watchdog_stop_ || armed_; });
        continue;
      }
      const std::uint64_t my_arm = arm_seq_;
      const auto burst_start = burst_start_;
      std::uint64_t last_progress_seq = armed_progress_seq_;
      auto last_progress_time = burst_start;
      const auto poll_interval =
          std::clamp(timeout_ / 4, std::chrono::milliseconds(10), std::chrono::milliseconds(50));

      while (!watchdog_stop_ && armed_ && arm_seq_ == my_arm) {
        watchdog_cv_.wait_for(lock, poll_interval,
                              [this, my_arm] { return watchdog_stop_ || !armed_ || arm_seq_ != my_arm; });
        if (watchdog_stop_ || !armed_ || arm_seq_ != my_arm) break;
        const auto now = std::chrono::steady_clock::now();
        const std::uint64_t seq = progress_seq_.load(std::memory_order_relaxed);
        if (seq != last_progress_seq) {
          last_progress_seq = seq;
          last_progress_time = now;
          continue;
        }
        if (now - last_progress_time >= timeout_) {
          report_hang_and_exit(now, burst_start, last_progress_time);
        }
      }
    }
  }

  [[nodiscard]] std::uint64_t now_offset_ns() const noexcept {
    const auto now = std::chrono::steady_clock::now();
    if (now <= t0_) return 0;
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now - t0_).count());
  }

  static constexpr std::size_t kMaxIntraPreempts = 256U;

  struct HookCtx {
    WorkerPool* pool = nullptr;
    std::size_t tid = 0;
  };

  static void preempt_trampoline(void* raw) noexcept {
    auto* ctx = static_cast<HookCtx*>(raw);
    if (ctx != nullptr && ctx->pool != nullptr) {
      ctx->pool->on_preempt_point(ctx->tid);
    }
  }

  [[nodiscard]] bool is_change_point(std::uint32_t step) const noexcept {
    for (const std::uint32_t cp : active_change_points_) {
      if (cp == step) return true;
    }
    return false;
  }

  void on_preempt_point(std::size_t tid) noexcept {
    if (active_mode_ == SchedMode::Contention) return;
    if (tid >= pool_threads_ || intra_preempts_[tid] >= kMaxIntraPreempts) return;
    ++intra_preempts_[tid];
    schedule_point(tid);
  }

  struct TopRunnable {
    std::size_t tid;
    std::uint32_t rank;
    std::size_t runnable;
  };

  [[nodiscard]] TopRunnable top_runnable() const noexcept {
    TopRunnable top{active_threads_, std::numeric_limits<std::uint32_t>::max(), 0};
    for (std::size_t t = 0; t < active_threads_; ++t) {
      if (thread_runnable_[t].load(std::memory_order_relaxed) != 1U) continue;
      ++top.runnable;
      const std::uint32_t r = prio_rank_[t].load(std::memory_order_relaxed);
      if (r < top.rank) {
        top.rank = r;
        top.tid = t;
      }
    }
    return top;
  }

  void schedule_point(std::size_t tid) noexcept {
    if (active_mode_ == SchedMode::Contention) return;
    thread_runnable_[tid].store(1U, std::memory_order_relaxed);

    if (active_mode_ == SchedMode::FuzzPctDelay) {
      const std::uint32_t my_rank = prio_rank_[tid].load(std::memory_order_relaxed);
      const auto [best_tid, best_rank, runnable_count] = top_runnable();
      std::uint32_t eff_rank = my_rank;
      bool changed = false;
      if (runnable_count >= 2U && best_tid == tid) {
        const std::uint32_t s = sched_step_.load(std::memory_order_relaxed);
        if (is_change_point(s)) {
          eff_rank = next_low_rank_.fetch_add(1U, std::memory_order_relaxed);
          prio_rank_[tid].store(eff_rank, std::memory_order_relaxed);
          sched_step_.fetch_add(1U, std::memory_order_relaxed);
          changed = true;
        } else {
          sched_step_.fetch_add(1U, std::memory_order_relaxed);
        }
      }
      if (runnable_count >= 2U && (changed || eff_rank > best_rank)) {
        const std::uint32_t delta = eff_rank > best_rank ? std::min<std::uint32_t>(eff_rank - best_rank, 8U) : 1U;
        for (std::uint32_t k = 0; k < delta; ++k) {
          for (std::uint32_t p = 0; p < 32U; ++p) cpu_pause();
          std::this_thread::yield();
        }
      }
      return;
    }

    auto wait_start = std::chrono::steady_clock::now();
    std::uint32_t observed_step = sched_step_.load(std::memory_order_relaxed);
    std::size_t spins = 0;
    for (;;) {
      if (thread_runnable_[tid].load(std::memory_order_relaxed) != 1U) {
        thread_runnable_[tid].store(1U, std::memory_order_relaxed);
      }
      const auto [best_tid, best_rank, runnable_count] = top_runnable();
      if (best_tid >= active_threads_) continue;
      if (best_tid == tid) {
        if (runnable_count <= 1U) return;
        const std::uint32_t s = sched_step_.load(std::memory_order_relaxed);
        if (is_change_point(s)) {
          prio_rank_[tid].store(next_low_rank_.fetch_add(1U, std::memory_order_relaxed), std::memory_order_relaxed);
          sched_step_.fetch_add(1U, std::memory_order_relaxed);
          std::this_thread::yield();
          spins = 0;
          wait_start = std::chrono::steady_clock::now();
          observed_step = sched_step_.load(std::memory_order_relaxed);
          continue;
        }
        sched_step_.fetch_add(1U, std::memory_order_relaxed);
        return;
      }
      if (spins < 64U) {
        ++spins;
        cpu_pause();
      } else {
        std::this_thread::yield();
      }
      const std::uint32_t cur_step = sched_step_.load(std::memory_order_relaxed);
      if (cur_step != observed_step) {
        observed_step = cur_step;
        spins = 0;
        wait_start = std::chrono::steady_clock::now();
        continue;
      }
      const auto now = std::chrono::steady_clock::now();
      if (now - wait_start >= std::chrono::microseconds(2000)) {
        std::uint8_t expected = 1U;
        static_cast<void>(thread_runnable_[best_tid].compare_exchange_strong(
            expected, 2U, std::memory_order_relaxed, std::memory_order_relaxed));
        spins = 0;
        wait_start = now;
        observed_step = sched_step_.load(std::memory_order_relaxed);
        std::this_thread::yield();
      }
    }
  }

  void run_one_op(std::size_t tid, std::size_t idx, const typename H::Op& op, SplitMix64& rng,
                  std::uint32_t skew_shift, AllocGuardState& local_alloc, std::uint64_t& prev_ret,
                  std::vector<RecordedEvent<H>>& out_ev) {
    worker_status_[tid].store(pack_worker_status(WorkerPhase::PreJitter, static_cast<std::uint32_t>(idx)),
                              std::memory_order_relaxed);
    if (active_mode_ == SchedMode::Contention) {
      apply_jitter(rng, skew_shift);
    } else {
      schedule_point(tid);
    }
    std::uint64_t inv = now_offset_ns();
    if (inv < prev_ret) inv = prev_ret;
    worker_status_[tid].store(pack_worker_status(WorkerPhase::InStep, static_cast<std::uint32_t>(idx)),
                              std::memory_order_relaxed);
    progress_seq_.fetch_add(1, std::memory_order_relaxed);
    typename H::Response resp{};
    {
      BurstAllocScope scope(local_alloc);
      resp = machine_->step(op);
    }
    if (active_mode_ != SchedMode::Contention) {
      thread_runnable_[tid].store(1U, std::memory_order_relaxed);
    }
    worker_status_[tid].store(pack_worker_status(WorkerPhase::PreJitter, static_cast<std::uint32_t>(idx + 1U)),
                              std::memory_order_relaxed);
    progress_seq_.fetch_add(1, std::memory_order_relaxed);
    std::uint64_t ret = now_offset_ns();
    if (ret < inv) ret = inv;
    prev_ret = ret;
    out_ev.push_back(RecordedEvent<H>{inv, ret, op, std::move(resp)});
  }

  void worker_loop(std::size_t tid) {
    AllocGuardState local_alloc{};
    for (;;) {
      start_barrier_.arrive_and_wait();
      if (stop_) {
        register_alloc_state(nullptr);
        return;
      }
      local_alloc.depth = 0;
      local_alloc.forbidden = 0;
      register_alloc_state(&local_alloc);
      g_in_worker = true;
      const std::size_t n_waves = num_waves_;
      const std::size_t w_size = wave_size_;
      SplitMix64 rng(burst_seed_ ^ ((tid + 1U) * 0x9e3779b97f4a7c15ULL));
      std::uint32_t skew_shift = 0;
      if (skew_mode_ == 1 && (tid % 2U) == 0U) skew_shift = 2;
      if (skew_mode_ == 2 && (tid % 2U) == 1U) skew_shift = 2;

      std::uint64_t prev_ret = 0;
      const std::size_t ops_total = tid < active_threads_ ? workload_->threads[tid].size() : 0U;
      if (tid < active_threads_) {
        HookCtx hook_ctx{this, tid};
        const styx::sched::ScopedHook hook(&WorkerPool::preempt_trampoline, &hook_ctx);
        const auto& ops = workload_->threads[tid];
        auto& out_ev = events_[tid];
        if (n_waves == 0) {
          for (std::size_t idx = 0; idx < ops.size(); ++idx) {
            run_one_op(tid, idx, ops[idx], rng, skew_shift, local_alloc, prev_ret, out_ev);
          }
        } else {
          std::size_t idx = 0;
          for (std::size_t wave = 0; wave < n_waves; ++wave) {
            const std::size_t end = std::min(ops.size(), idx + w_size);
            for (; idx < end; ++idx) {
              run_one_op(tid, idx, ops[idx], rng, skew_shift, local_alloc, prev_ret, out_ev);
            }
            worker_status_[tid].store(pack_worker_status(WorkerPhase::WaveBarrier, static_cast<std::uint32_t>(idx)),
                                      std::memory_order_relaxed);
            progress_seq_.fetch_add(1, std::memory_order_relaxed);
            wave_barrier_.arrive_and_wait();
          }
        }
        if (active_mode_ != SchedMode::Contention) {
          thread_runnable_[tid].store(0U, std::memory_order_relaxed);
        }
      } else if (n_waves > 0) {
        for (std::size_t wave = 0; wave < n_waves; ++wave) {
          worker_status_[tid].store(pack_worker_status(WorkerPhase::WaveBarrier, 0), std::memory_order_relaxed);
          progress_seq_.fetch_add(1, std::memory_order_relaxed);
          wave_barrier_.arrive_and_wait();
        }
      }

      worker_status_[tid].store(pack_worker_status(WorkerPhase::Done, static_cast<std::uint32_t>(ops_total)),
                                std::memory_order_relaxed);
      progress_seq_.fetch_add(1, std::memory_order_relaxed);
      worker_forbidden_[tid] = local_alloc.forbidden;
      g_in_worker = false;
      register_alloc_state(nullptr);
      end_barrier_.arrive_and_wait();
    }
  }

  std::size_t pool_threads_;
  std::chrono::milliseconds timeout_;
  SpinBarrier start_barrier_;
  SpinBarrier end_barrier_;
  SpinBarrier wave_barrier_;
  bool stop_ = false;
  Impl* machine_ = nullptr;
  const ConcurrentWorkload<H>* workload_ = nullptr;
  std::size_t active_threads_ = 0;
  std::uint64_t burst_seed_ = 0;
  std::size_t wave_size_ = 0;
  std::size_t num_waves_ = 0;
  std::uint32_t skew_mode_ = 0;
  SchedMode active_mode_ = SchedMode::Contention;
  std::vector<std::uint32_t> active_change_points_;
  std::chrono::steady_clock::time_point t0_{};
  std::vector<std::vector<RecordedEvent<H>>> events_;
  std::vector<std::uint64_t> worker_forbidden_;
  std::vector<std::size_t> intra_preempts_;
  std::atomic<std::uint64_t> progress_seq_{0};
  std::atomic<std::uint8_t> main_phase_{0};
  std::atomic<std::uint32_t> sched_step_{0};
  std::atomic<std::uint32_t> next_low_rank_{0};
  std::unique_ptr<std::atomic<std::uint64_t>[]> worker_status_;
  std::unique_ptr<std::atomic<std::uint32_t>[]> prio_rank_;
  std::unique_ptr<std::atomic<std::uint8_t>[]> thread_runnable_;
  std::mutex watchdog_mu_;
  std::condition_variable watchdog_cv_;
  bool watchdog_stop_ = false;
  bool armed_ = false;
  std::uint64_t arm_seq_ = 0;
  std::uint64_t armed_progress_seq_ = 0;
  const ConcurrentWorkload<H>* active_workload_ = nullptr;
  std::size_t watchdog_active_threads_ = 0;
  std::chrono::steady_clock::time_point burst_start_{};
  std::vector<std::thread> workers_;
  std::thread watchdog_thread_;
  HangHandler hang_handler_ = nullptr;
  void* hang_ctx_ = nullptr;
};

[[nodiscard]] inline int replay_workload_out_of_process(const std::string& path, std::size_t num_threads,
                                                        std::size_t retries, std::uint64_t max_steps,
                                                        std::uint64_t deadlock_timeout_ms,
                                                        bool hang_check_only = false,
                                                        const std::string& history_out = "") {
  posix_spawn_file_actions_t actions{};
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
  std::string self = self_executable_path();
  std::string f_replay = "--replay-workload";
  std::string a_path = path;
  std::string f_threads = "--threads";
  std::string a_threads = std::to_string(num_threads);
  std::string f_retries = "--retries";
  std::string a_retries = std::to_string(retries);
  std::string f_steps = "--linearize-steps";
  std::string a_steps = std::to_string(max_steps);
  std::string f_timeout = "--deadlock-timeout";
  std::string a_timeout = std::to_string(deadlock_timeout_ms);
  std::string f_hang_only = "--hang-check-only";
  std::string f_hist = "--history-out";
  std::string a_hist = history_out;
  std::vector<char*> argv{self.data(),   f_replay.data(),  a_path.data(),   f_threads.data(), a_threads.data(),
                          f_retries.data(), a_retries.data(), f_steps.data(), a_steps.data(), f_timeout.data(),
                          a_timeout.data()};
  if (hang_check_only) argv.push_back(f_hang_only.data());
  if (!history_out.empty()) {
    argv.push_back(f_hist.data());
    argv.push_back(a_hist.data());
  }
  argv.push_back(nullptr);
  pid_t pid = 0;
  const int rc = posix_spawn(&pid, self.c_str(), &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) return -1;
  int status = 0;
  if (waitpid(pid, &status, 0) != pid) return -1;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return 128 + WTERMSIG(status);
}

template <class H>
[[nodiscard]] const ConcurrentWorkload<H>& write_shrink_outputs(const ConcurrentWorkload<H>& shrunk,
                                                                const ConcurrentWorkload<H>& fallback,
                                                                const Bytes& fallback_hist, int code,
                                                                const std::string& scratch,
                                                                const std::string& min_work,
                                                                const std::string& min_hist, std::uint64_t max_steps,
                                                                std::uint64_t deadlock_timeout_ms) {
  const ConcurrentWorkload<H>* kept = &shrunk;
  if (!min_hist.empty() && is_in_process_shrinkable(code)) {
    const std::string tmp = min_hist + ".candidate";
    std::remove(tmp.c_str());
    write_file(scratch, encode_workload(shrunk));
    const int rc = replay_workload_out_of_process(scratch, std::max<std::size_t>(1, shrunk.threads.size()), 8,
                                                  max_steps, deadlock_timeout_ms, false, tmp);
    const auto hist = read_file(tmp);
    std::remove(tmp.c_str());
    if (rc != code) {
      kept = &fallback;
      if (!fallback_hist.empty()) write_file(min_hist, fallback_hist);
    } else if (hist && !hist->empty()) {
      write_file(min_hist, *hist);
    } else {
      std::remove(min_hist.c_str());
    }
  }
  std::remove(scratch.c_str());
  if (!min_work.empty()) write_file(min_work, encode_workload(*kept));
  return *kept;
}

template <class H, class Impl>
class ConcurrentShrinker {
 public:
  ConcurrentShrinker(ConcurrentWorkload<H> work, Bytes initial_hist, int code, std::size_t pool_threads,
                     std::uint64_t max_steps, std::uint64_t deadlock_timeout_ms, std::string scratch,
                     WorkerPool<H, Impl>* pool, SchedPolicy sched_policy = SchedPolicy::Portfolio,
                     std::uint8_t pct_depth = 3U)
      : best_(std::move(work)),
        best_hist_(std::move(initial_hist)),
        code_(code),
        pool_threads_(pool_threads),
        max_steps_(max_steps),
        deadlock_timeout_ms_(deadlock_timeout_ms),
        scratch_(std::move(scratch)),
        pool_(pool),
        sched_policy_(sched_policy),
        pct_depth_(pct_depth),
        start_time_(std::chrono::steady_clock::now()),
        initial_ops_(best_.total_ops()) {}

  void set_outputs(std::string min_work, std::string min_hist) {
    min_work_ = std::move(min_work);
    min_hist_ = std::move(min_hist);
  }

  [[nodiscard]] const ConcurrentWorkload<H>& run() {
    struct HangHandlerGuard {
      WorkerPool<H, Impl>* pool;
      ~HangHandlerGuard() {
        if (pool != nullptr) pool->set_hang_handler(nullptr, nullptr);
      }
    };
    if (pool_ != nullptr) pool_->set_hang_handler(&ConcurrentShrinker::on_candidate_hang, this);
    const HangHandlerGuard hang_guard{pool_};
    for (int round = 0; round < 3 && !budget_exhausted(); ++round) {
      const Bytes before = encode_workload(best_);
      phase_ddmin();
      phase_drop_idle_threads();
      phase_schedule();
      phase_config();
      phase_structure();
      phase_payloads();
      if (encode_workload(best_) == before) break;
    }
    return best_;
  }

  [[nodiscard]] const Bytes& best_history() const noexcept { return best_hist_; }
  [[nodiscard]] std::size_t candidates() const noexcept { return tried_; }

 private:
  static void on_candidate_hang(void* ctx) { static_cast<ConcurrentShrinker*>(ctx)->finish_out_of_process(); }

  [[noreturn]] void finish_out_of_process() {
    std::printf("styx shrink: a shrink candidate hung; finishing the shrink out of process\n");
    std::fflush(stdout);
    ConcurrentShrinker rest(best_, best_hist_, code_, pool_threads_, max_steps_, deadlock_timeout_ms_, scratch_,
                            nullptr, sched_policy_, pct_depth_);
    const ConcurrentWorkload<H>& kept = write_shrink_outputs(rest.run(), best_, best_hist_, code_, scratch_, min_work_,
                                                             min_hist_, max_steps_, deadlock_timeout_ms_);
    std::printf("styx shrink: exit %d, %zu ops -> shrunk to %zu op(s) across %zu thread(s) after %zu candidates\n",
                code_, initial_ops_, kept.total_ops(), kept.threads.size(), tried_ + rest.candidates());
    std::fflush(stdout);
    std::fflush(stderr);
    ::_exit(code_);
  }

  [[nodiscard]] bool budget_exhausted() const noexcept {
    if (pool_ != nullptr) return tried_ >= 400;
    const auto elapsed = std::chrono::steady_clock::now() - start_time_;
    const auto max_time = code_ == kDeadlock ? std::chrono::seconds(60) : std::chrono::seconds(20);
    return tried_ >= 120 || elapsed >= max_time;
  }

  [[nodiscard]] static std::vector<std::uint32_t> shift_change_points(const std::vector<std::uint32_t>& cps,
                                                                      std::size_t delta) {
    std::vector<std::uint32_t> out;
    out.reserve(cps.size());
    for (const std::uint32_t cp : cps) {
      const std::uint32_t shifted =
          static_cast<std::uint64_t>(cp) > delta ? static_cast<std::uint32_t>(cp - delta) : std::uint32_t{0};
      if (std::find(out.begin(), out.end(), shifted) == out.end()) out.push_back(shifted);
    }
    std::sort(out.begin(), out.end());
    return out;
  }

  [[nodiscard]] static std::vector<SchedulePlan> shifted_schedules(const SchedulePlan& sched, std::size_t removed) {
    std::vector<SchedulePlan> out;
    if (sched.mode != SchedMode::PctPriority || removed == 0U || sched.change_points.empty()) return out;
    for (const std::size_t delta : {removed, removed * 2U}) {
      SchedulePlan plan = sched;
      plan.change_points = shift_change_points(sched.change_points, delta);
      out.push_back(std::move(plan));
    }
    return out;
  }

  bool try_out_of_process(ConcurrentWorkload<H>& cand) {
    write_file(scratch_, encode_workload(cand));
    if (replay_workload_out_of_process(scratch_, std::max<std::size_t>(1, cand.threads.size()), 8, max_steps_,
                                       deadlock_timeout_ms_, code_ == kDeadlock) != code_) {
      return false;
    }
    best_ = std::move(cand);
    return true;
  }

  bool accept(ConcurrentWorkload<H> cand, bool allow_reschedule = true) {
    if (budget_exhausted()) return false;
    ++tried_;
    const std::size_t best_ops = best_.total_ops();
    const std::size_t cand_ops = cand.total_ops();
    const std::size_t removed = best_ops > cand_ops ? best_ops - cand_ops : 0U;
    const std::vector<SchedulePlan> shifts =
        allow_reschedule ? shifted_schedules(cand.sched, removed) : std::vector<SchedulePlan>{};
    if (pool_ != nullptr) {
      SplitMix64 retry_rng(cand.burst_seed ^ 0x517cc1b727220a95ULL);
      const std::size_t max_tries = allow_reschedule ? 24U : 4U;
      for (std::size_t r = 0; r < max_tries; ++r) {
        ConcurrentWorkload<H> trial = cand;
        const std::uint64_t bseed = r == 0U ? cand.burst_seed : retry_rng.next_u64();
        if (allow_reschedule && r > 0U) {
          if (r <= shifts.size()) {
            trial.sched = shifts[r - 1U];
          } else if (r >= 3U) {
            trial.sched = make_schedule_plan(retry_rng, std::max<std::size_t>(1U, cand.threads.size()), cand_ops,
                                             sched_policy_, pct_depth_);
          }
        }
        const ConcurrentOutcome<H> out = pool_->execute(trial, bseed, max_steps_, "");
        if (out.code == code_) {
          trial.burst_seed = bseed;
          best_ = std::move(trial);
          if (!out.history.empty()) best_hist_ = out.history;
          return true;
        }
      }
      return false;
    }
    if (try_out_of_process(cand)) return true;
    for (std::size_t i = 0; i < shifts.size(); ++i) {
      if (shifts[i].change_points == cand.sched.change_points) continue;
      if (i > 0U && shifts[i].change_points == shifts[i - 1U].change_points) continue;
      ConcurrentWorkload<H> shifted = cand;
      shifted.sched = shifts[i];
      if (try_out_of_process(shifted)) return true;
    }
    return false;
  }

  template <class T, class Rebuild>
  void shrink_bytes(const T& value, Rebuild rebuild) {
    Bytes bytes;
    append(bytes, value);
    const auto try_zero_from = [&](std::size_t start) {
      if (start >= bytes.size() || budget_exhausted()) return false;
      bool any_nonzero = false;
      for (std::size_t j = start; j < bytes.size(); ++j) {
        if (bytes[j] != 0) {
          any_nonzero = true;
          break;
        }
      }
      if (!any_nonzero) return false;
      Bytes cand = bytes;
      for (std::size_t j = start; j < cand.size(); ++j) cand[j] = 0;
      const auto decoded = decode_all<T>(cand);
      if (decoded && Ranges<T>::ok(*decoded) && rebuild(*decoded)) {
        bytes = std::move(cand);
        return true;
      }
      return false;
    };
    if (try_zero_from(0)) return;
    if (bytes.size() > 1U) static_cast<void>(try_zero_from(1));
    for (std::size_t i = 0; i < bytes.size() && !budget_exhausted(); ++i) {
      if (bytes[i] == 0) continue;
      std::uint32_t lo = 0;
      std::uint32_t hi = bytes[i];
      {
        Bytes cand = bytes;
        cand[i] = 0;
        const auto decoded = decode_all<T>(cand);
        if (decoded && Ranges<T>::ok(*decoded) && rebuild(*decoded)) {
          bytes = std::move(cand);
          continue;
        }
        lo = 1;
      }
      while (lo < hi && !budget_exhausted()) {
        const std::uint32_t mid = lo + (hi - lo) / 2;
        Bytes cand = bytes;
        cand[i] = static_cast<std::uint8_t>(mid);
        const auto decoded = decode_all<T>(cand);
        if (decoded && Ranges<T>::ok(*decoded) && rebuild(*decoded)) {
          bytes = std::move(cand);
          hi = mid;
        } else {
          lo = mid + 1;
        }
      }
    }
  }

  template <class T, class Rebuild>
  void shrink_structure(T value, Rebuild rebuild) {
    for (bool improved = true; improved && !budget_exhausted();) {
      improved = false;
      for (auto&& c : Candidates<T>::of(value)) {
        if (budget_exhausted()) break;
        if (Ranges<T>::ok(c) && rebuild(c)) {
          value = c;
          improved = true;
          break;
        }
      }
    }
  }

  void phase_config() {
    shrink_structure(best_.config, [this](const typename H::Config& c) {
      ConcurrentWorkload<H> w = best_;
      w.config = c;
      return accept(std::move(w));
    });
    shrink_bytes(best_.config, [this](const typename H::Config& c) {
      ConcurrentWorkload<H> w = best_;
      w.config = c;
      return accept(std::move(w));
    });
  }

  void phase_ddmin() {
    for (std::size_t t = 0; t < best_.threads.size() && !budget_exhausted(); ++t) {
      std::size_t n = 2;
      while (best_.threads[t].size() >= 2 && !budget_exhausted()) {
        const std::size_t len = best_.threads[t].size();
        const std::size_t chunk = (len + n - 1) / n;
        bool reduced = false;
        for (std::size_t start = 0; start < len && !reduced && !budget_exhausted(); start += chunk) {
          ConcurrentWorkload<H> w = best_;
          const auto first = w.threads[t].begin() + static_cast<std::ptrdiff_t>(start);
          const auto last = w.threads[t].begin() + static_cast<std::ptrdiff_t>(std::min(len, start + chunk));
          w.threads[t].erase(first, last);
          if (accept(std::move(w))) {
            n = std::max<std::size_t>(n - 1, 2);
            reduced = true;
          }
        }
        if (!reduced) {
          if (n >= len) break;
          n = std::min(len, n * 2);
        }
      }
      if (best_.threads[t].size() == 1 && !budget_exhausted()) {
        ConcurrentWorkload<H> w = best_;
        w.threads[t].clear();
        static_cast<void>(accept(std::move(w)));
      }
    }
  }

  void phase_drop_idle_threads() {
    bool changed = true;
    while (changed && best_.threads.size() > 1 && !budget_exhausted()) {
      changed = false;
      for (std::size_t drop = best_.threads.size(); drop-- > 0 && !budget_exhausted();) {
        if (!best_.threads[drop].empty()) continue;
        ConcurrentWorkload<H> w = best_;
        w.threads.erase(w.threads.begin() + static_cast<std::ptrdiff_t>(drop));
        if (!w.sched.init_priority.empty()) {
          std::erase(w.sched.init_priority, static_cast<std::uint8_t>(drop));
          for (std::uint8_t& p : w.sched.init_priority) {
            if (p > static_cast<std::uint8_t>(drop)) --p;
          }
        }
        bool allowed = true;
        for (std::size_t nt = 0; nt < w.threads.size() && allowed; ++nt) {
          for (const auto& op : w.threads[nt]) {
            if (!impl_allows_op<Impl>(nt, w.threads.size(), op)) {
              allowed = false;
              break;
            }
          }
        }
        if (allowed && accept(std::move(w))) {
          changed = true;
          break;
        }
      }
    }
  }

  void phase_schedule() {
    if (best_.sched.mode != SchedMode::PctPriority && best_.sched.mode != SchedMode::FuzzPctDelay) return;
    if (best_.sched.change_points.size() > 1U && !budget_exhausted()) {
      ConcurrentWorkload<H> w = best_;
      w.sched.change_points.clear();
      static_cast<void>(accept(std::move(w), false));
    }
    for (std::size_t i = best_.sched.change_points.size(); i-- > 0U && !budget_exhausted();) {
      ConcurrentWorkload<H> w = best_;
      w.sched.change_points.erase(w.sched.change_points.begin() + static_cast<std::ptrdiff_t>(i));
      static_cast<void>(accept(std::move(w), false));
    }
    for (std::size_t i = 0; i < best_.sched.change_points.size() && !budget_exhausted(); ++i) {
      std::uint32_t lo = i == 0U ? 0U : best_.sched.change_points[i - 1U] + 1U;
      std::uint32_t hi = best_.sched.change_points[i];
      if (hi <= lo) continue;
      {
        ConcurrentWorkload<H> w = best_;
        w.sched.change_points[i] = lo;
        if (accept(std::move(w), false)) continue;
      }
      ++lo;
      while (lo < hi && !budget_exhausted()) {
        const std::uint32_t mid = lo + (hi - lo) / 2U;
        ConcurrentWorkload<H> w = best_;
        w.sched.change_points[i] = mid;
        if (accept(std::move(w), false)) {
          hi = mid;
        } else {
          lo = mid + 1U;
        }
      }
    }
  }

  void phase_structure() {
    const std::size_t nt = best_.threads.size();
    for (std::size_t t = 0; t < nt && !budget_exhausted(); ++t) {
      for (std::size_t i = 0; i < best_.threads[t].size() && !budget_exhausted(); ++i) {
        shrink_structure(best_.threads[t][i], [this, t, i, nt](const typename H::Op& op) {
          if (!impl_allows_op<Impl>(t, nt, op)) return false;
          ConcurrentWorkload<H> w = best_;
          w.threads[t][i] = op;
          return accept(std::move(w));
        });
      }
    }
  }

  void phase_payloads() {
    const std::size_t nt = best_.threads.size();
    for (std::size_t t = 0; t < nt && !budget_exhausted(); ++t) {
      for (std::size_t i = 0; i < best_.threads[t].size() && !budget_exhausted(); ++i) {
        shrink_bytes(best_.threads[t][i], [this, t, i, nt](const typename H::Op& op) {
          if (!impl_allows_op<Impl>(t, nt, op)) return false;
          ConcurrentWorkload<H> w = best_;
          w.threads[t][i] = op;
          return accept(std::move(w));
        });
      }
    }
  }

  ConcurrentWorkload<H> best_;
  Bytes best_hist_;
  int code_;
  std::size_t pool_threads_;
  std::uint64_t max_steps_;
  std::uint64_t deadlock_timeout_ms_;
  std::string scratch_;
  WorkerPool<H, Impl>* pool_;
  SchedPolicy sched_policy_;
  std::uint8_t pct_depth_;
  std::chrono::steady_clock::time_point start_time_;
  std::size_t initial_ops_;
  std::string min_work_;
  std::string min_hist_;
  std::size_t tried_ = 0;
};

template <class H, class Impl>
int replay_history_file(const std::string& path, std::uint64_t max_steps) {
  const auto bytes = read_file(path);
  if (!bytes) return kUsage;
  const auto lin = call_oracle_linearize<H>(*bytes, max_steps);
  if (lin.status != STYX_OK || lin.payload.empty()) {
    std::fprintf(stderr, "styx replay-history: oracle decode/internal error (%d)\n", lin.status);
    return kOracleError;
  }
  if (lin.verdict_tag == 0) {
    std::printf("styx replay-history: linearizable\n");
    return kPass;
  }
  if (lin.verdict_tag == 1) {
    std::printf("styx replay-history: non-linearizable\n");
    return kMismatch;
  }
  if (lin.verdict_tag == 2) {
    if (!lin.unknown_detail) {
      std::printf("styx replay-history: malformed history\n");
      return kOracleError;
    }
    print_unknown_detail(stdout, "styx replay-history: unknown", *lin.unknown_detail);
    return kUnknown;
  }
  std::printf("styx replay-history: malformed history\n");
  return kOracleError;
}

template <class H, class Impl>
int replay_workload_file(const std::string& path, std::size_t num_threads, std::size_t retries,
                         std::uint64_t max_steps, std::uint64_t deadlock_timeout_ms, const std::string& history_out,
                         bool hang_check_only = false) {
  const auto bytes = read_file(path);
  if (!bytes) return kUsage;
  const auto w = decode_workload<H>(*bytes);
  if (!w) return kUsage;
  const std::size_t threads = std::max<std::size_t>(1, std::max(num_threads, w->threads.size()));
  WorkerPool<H, Impl> pool(threads, deadlock_timeout_ms);
  SplitMix64 rng(w->burst_seed ^ 0x9e3779b97f4a7c15ULL);
  const std::size_t count = std::max<std::size_t>(1, retries);
  std::size_t unknown_count = 0;
  Bytes first_unknown_hist;
  std::optional<UnknownDetail<H>> first_unknown_detail;
  for (std::size_t r = 0; r < count; ++r) {
    const std::uint64_t bseed = r == 0 ? w->burst_seed : rng.next_u64();
    const ConcurrentOutcome<H> out = pool.execute(*w, bseed, max_steps, "", hang_check_only);
    if (out.unknown) {
      ++unknown_count;
      if (first_unknown_hist.empty() && !out.history.empty()) first_unknown_hist = out.history;
      if (!first_unknown_detail) first_unknown_detail = out.unknown_detail;
      continue;
    }
    if (out.code != kPass) {
      if (!history_out.empty() && !out.history.empty()) write_file(history_out, out.history);
      if (unknown_count > 0) {
        std::fprintf(stderr,
                     "styx replay-workload: %zu/%zu attempt(s) hit the linearizability step limit (%llu)\n",
                     unknown_count, count, static_cast<unsigned long long>(max_steps));
        if (first_unknown_detail) {
          print_unknown_detail(stderr, "styx replay-workload: unknown detail", *first_unknown_detail);
        }
      }
      std::printf("styx replay-workload: %s on attempt %zu\n", verdict_name(out.code), r + 1);
      return out.code;
    }
  }
  if (unknown_count == count) {
    if (!history_out.empty() && !first_unknown_hist.empty()) write_file(history_out, first_unknown_hist);
    std::fprintf(stderr, "styx replay-workload: all %zu attempt(s) hit the linearizability step limit (%llu)\n",
                 count, static_cast<unsigned long long>(max_steps));
    if (first_unknown_detail) {
      print_unknown_detail(stderr, "styx replay-workload: unknown detail", *first_unknown_detail);
    }
    return kUnknown;
  }
  if (unknown_count > 0) {
    std::fprintf(stderr,
                 "styx replay-workload: %zu/%zu attempt(s) hit the linearizability step limit (%llu) before passing\n",
                 unknown_count, count, static_cast<unsigned long long>(max_steps));
    if (first_unknown_detail) {
      print_unknown_detail(stderr, "styx replay-workload: unknown detail", *first_unknown_detail);
    }
  }
  return kPass;
}

template <class H, class Impl>
int shrink_workload_and_report(const std::string& work_path, const std::string& history_out,
                               std::size_t num_threads, std::uint64_t max_steps, std::uint64_t deadlock_timeout_ms,
                               SchedPolicy sched_policy = SchedPolicy::Portfolio, std::uint8_t pct_depth = 3U) {
  const auto bytes = read_file(work_path);
  if (!bytes) return kUsage;
  const auto orig = decode_workload<H>(*bytes);
  if (!orig) {
    std::fprintf(stderr, "styx shrink: artifact is not a valid concurrent workload\n");
    return kUsage;
  }
  const std::string min_work = work_path + ".min";
  write_file(min_work, *bytes);
  const std::string scratch = work_path + ".candidate";
  write_file(scratch, *bytes);
  const std::size_t threads = std::max<std::size_t>(1, std::max(num_threads, orig->threads.size()));
  const int code = replay_workload_out_of_process(scratch, threads, 8, max_steps, deadlock_timeout_ms);
  if (code <= kPass || code == kOracleError || code == kUnknown || code == kUsage) {
    if (code == kOracleError || code == kUnknown || code == kUsage) {
      std::fprintf(stderr, "styx shrink: concurrent replay returned non-shrinkable status %d\n", code);
    } else {
      std::fprintf(stderr, "styx shrink: concurrent failure did not reproduce out of process\n");
    }
    std::remove(scratch.c_str());
    return code == kOracleError || code == kUnknown || code == kUsage ? code : kMismatch;
  }
  ConcurrentShrinker<H, Impl> shrinker(*orig, Bytes{}, code, threads, max_steps, deadlock_timeout_ms, scratch, nullptr,
                                       sched_policy, pct_depth);
  const ConcurrentWorkload<H>& best = shrinker.run();
  const ConcurrentWorkload<H>& kept = write_shrink_outputs(best, *orig, Bytes{}, code, scratch, min_work, history_out,
                                                           max_steps, deadlock_timeout_ms);
  std::printf("styx shrink: exit %d, %zu ops -> shrunk to %zu op(s) across %zu thread(s) after %zu candidates\n", code,
              orig->total_ops(), kept.total_ops(), kept.threads.size(), shrinker.candidates());
  return code;
}

template <class H, class Impl>
int run_concurrent_check(std::uint64_t seed, std::uint64_t runs, std::uint64_t max_ops, std::size_t num_threads,
                         std::uint64_t max_steps, std::uint64_t deadlock_timeout_ms, SchedPolicy sched_policy,
                         std::uint8_t pct_depth, const std::string& work_path, const std::string& hist_path) {
  if constexpr (!H::state_has_beq && !H::state_has_hashable) {
    std::fprintf(stderr,
                 "styx warning: %s State lacks BEq and Hashable; linearizability search is unmemoized and may hit the step budget "
                 "(add deriving BEq, Hashable to State)\n",
                 std::string(H::name).c_str());
  } else if constexpr (!H::state_has_beq && H::state_has_hashable) {
    std::fprintf(stderr,
                 "styx warning: %s State lacks BEq; linearizability search is unmemoized and may hit the step budget "
                 "(add deriving BEq to State)\n",
                 std::string(H::name).c_str());
  } else if constexpr (H::state_has_beq && !H::state_has_hashable) {
    std::fprintf(stderr,
                 "styx warning: %s State has BEq but lacks Hashable; falling back to observe() hash "
                 "(add deriving Hashable to State)\n",
                 std::string(H::name).c_str());
  }
  WorkerPool<H, Impl> pool(num_threads, deadlock_timeout_ms);
  SplitMix64 rng(seed);
  std::uint64_t unknown_count = 0;
  std::uint64_t executed = 0;
  std::size_t max_observed_points = 0;
  bool has_first_unknown = false;
  ConcurrentWorkload<H> first_unknown_work{};
  Bytes first_unknown_hist;
  std::optional<UnknownDetail<H>> first_unknown_detail;
  for (std::uint64_t run = 0; run < runs; ++run) {
    const auto w = arbitrary_workload<H, Impl>(rng, num_threads, static_cast<std::size_t>(max_ops), sched_policy,
                                               pct_depth, max_observed_points);
    if (!w) {
      if (!work_path.empty()) std::remove(work_path.c_str());
      std::fprintf(stderr, "styx: fewer than 2 threads accept any Op under allows_op for --threads %zu\n", num_threads);
      return kUsage;
    }
    ++executed;
    const ConcurrentOutcome<H> out = pool.execute(*w, w->burst_seed, max_steps, work_path);
    max_observed_points = std::max(max_observed_points, static_cast<std::size_t>(out.sched_points_observed));
    if (out.unknown) {
      ++unknown_count;
      if (!has_first_unknown) {
        has_first_unknown = true;
        first_unknown_work = *w;
        first_unknown_hist = out.history;
        first_unknown_detail = out.unknown_detail;
      }
      continue;
    }
    if (out.code == kPass) continue;

    const std::string min_work = work_path.empty() ? std::string() : (work_path + ".min");
    const std::string min_hist = hist_path.empty() ? std::string() : (hist_path + ".min");
    if (!work_path.empty()) {
      write_file(work_path, encode_workload(*w));
      write_file(min_work, encode_workload(*w));
    }
    if (!hist_path.empty() && !out.history.empty()) {
      write_file(hist_path, out.history);
      write_file(min_hist, out.history);
    }
    std::printf("styx check: %s at concurrent run %llu (%zu threads, seed %llu); workload written to %s\n",
                verdict_name(out.code), static_cast<unsigned long long>(run), num_threads,
                static_cast<unsigned long long>(seed), work_path.empty() ? "(none)" : work_path.c_str());
    if (!is_in_process_shrinkable(out.code)) return out.code;
    const std::string scratch = work_path.empty() ? "styx-concurrent.candidate" : (work_path + ".candidate");
    ConcurrentShrinker<H, Impl> shrinker(*w, out.history, out.code, num_threads, max_steps, deadlock_timeout_ms,
                                         scratch, &pool, sched_policy, pct_depth);
    shrinker.set_outputs(min_work, min_hist);
    const ConcurrentWorkload<H>& best = shrinker.run();
    if (!min_work.empty()) write_file(min_work, encode_workload(best));
    if (!min_hist.empty() && !shrinker.best_history().empty()) write_file(min_hist, shrinker.best_history());
    std::printf("styx shrink: exit %d, %zu ops -> shrunk to %zu op(s) across %zu thread(s) after %zu candidates\n",
                out.code, w->total_ops(), best.total_ops(), best.threads.size(), shrinker.candidates());
    return out.code;
  }
  if (executed > 0 && (unknown_count == executed || unknown_count * 10 > executed)) {
    if (!work_path.empty() && has_first_unknown) write_file(work_path, encode_workload(first_unknown_work));
    if (!hist_path.empty() && !first_unknown_hist.empty()) write_file(hist_path, first_unknown_hist);
    std::fprintf(stderr,
                 "styx check: %llu/%llu concurrent histories hit the linearizability step limit (%llu); "
                 "lower --max-ops or raise --linearize-steps\n",
                 static_cast<unsigned long long>(unknown_count), static_cast<unsigned long long>(executed),
                 static_cast<unsigned long long>(max_steps));
    if (first_unknown_detail) {
      print_unknown_detail(stderr, "styx check: unknown detail", *first_unknown_detail);
    }
    return kUnknown;
  }
  if (!work_path.empty()) std::remove(work_path.c_str());
  std::printf("styx check: %llu concurrent runs (%zu threads), %s is linearizable against the Lean oracle\n",
              static_cast<unsigned long long>(executed - unknown_count), num_threads, std::string(H::name).c_str());
  if (unknown_count > 0) {
    std::printf("styx check: %llu run(s) skipped at step budget\n", static_cast<unsigned long long>(unknown_count));
    if (first_unknown_detail) {
      print_unknown_detail(stdout, "styx check: first unknown", *first_unknown_detail);
    }
  }
  return kPass;
}

}
