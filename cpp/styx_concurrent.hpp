#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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
      while (generation_.load(std::memory_order_acquire) == gen) {
        if (++spins >= 64) {
          spins = 0;
          std::this_thread::yield();
        } else {
          cpu_pause();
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

template <class H>
struct ConcurrentWorkload {
  std::uint64_t burst_seed = 0;
  typename H::Config config{};
  std::vector<std::vector<typename H::Op>> threads;

  [[nodiscard]] std::size_t total_ops() const noexcept {
    std::size_t total = 0;
    for (const auto& t : threads) total += t.size();
    return total;
  }
};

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
  ConcurrentWorkload<H> w{*seed, *cfg, {}};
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
  if (!in.at_end()) return std::nullopt;
  return w;
}

template <class H, class Impl, class R>
[[nodiscard]] std::optional<ConcurrentWorkload<H>> arbitrary_workload(R& rng, std::size_t num_threads,
                                                                      std::size_t max_ops) {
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
  return w;
}

template <class H>
struct RecordedEvent {
  std::uint64_t inv_ts = 0;
  std::uint64_t ret_ts = 0;
  typename H::Op op{};
  typename H::Response resp{};
};

struct LinearizeCallResult {
  std::int32_t status = STYX_OK;
  std::uint8_t verdict_tag = 0;
  Bytes payload;
};

[[nodiscard]] inline LinearizeCallResult call_oracle_linearize(const Bytes& history, std::uint64_t max_steps) {
  oracle_runtime_init();
  LinearizeCallResult res;
  res.status = OracleHandle::call(res.payload, [&](std::uint8_t* buf, std::size_t* len) {
    return styx_oracle_linearize(history.data(), history.size(), max_steps, buf, len);
  });
  if (res.status == STYX_OK && !res.payload.empty()) res.verdict_tag = res.payload[0];
  return res;
}

struct ConcurrentOutcome {
  int code = kPass;
  bool unknown = false;
  Bytes history;
};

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

template <class H, class Impl>
class WorkerPool {
 public:
  explicit WorkerPool(std::size_t num_threads)
      : pool_threads_(num_threads),
        start_barrier_(num_threads + 1),
        end_barrier_(num_threads + 1),
        wave_barrier_(num_threads),
        events_(num_threads),
        worker_forbidden_(num_threads, 0) {
    workers_.reserve(num_threads);
    for (std::size_t tid = 0; tid < num_threads; ++tid) {
      workers_.emplace_back([this, tid] { worker_loop(tid); });
    }
  }

  WorkerPool(const WorkerPool&) = delete;
  WorkerPool& operator=(const WorkerPool&) = delete;

  ~WorkerPool() {
    stop_ = true;
    start_barrier_.arrive_and_wait();
    for (auto& th : workers_) {
      if (th.joinable()) th.join();
    }
  }

  [[nodiscard]] ConcurrentOutcome execute(const ConcurrentWorkload<H>& w, std::uint64_t burst_seed,
                                          std::uint64_t max_steps, const std::string& prewrite_work_path) {
    install_alloc_hook_once();
    ConcurrentOutcome out;
    if (!prewrite_work_path.empty()) {
      ConcurrentWorkload<H> stamped = w;
      stamped.burst_seed = burst_seed;
      write_file(prewrite_work_path, encode_workload(stamped));
    }
    const ArtifactSuppressGuard suppress_artifact;

    auto created = Impl::create(w.config);
    if (!created) {
      Bytes hist;
      append(hist, w.config);
      hist.push_back(1);
      append(hist, created.error());
      out.history = std::move(hist);
      const auto lin = call_oracle_linearize(out.history, max_steps);
      if (lin.status != STYX_OK || lin.payload.empty()) {
        out.code = kOracleError;
      } else if (lin.verdict_tag == 0) {
        out.code = kPass;
      } else if (lin.verdict_tag == 1) {
        out.code = kMismatch;
      } else if (lin.verdict_tag == 2) {
        out.unknown = true;
      } else {
        out.code = kOracleError;
      }
      return out;
    }

    Impl& machine = *created;
    if (!check_whitebox_invariants(std::as_const(machine))) {
      out.code = kInvariantFailed;
      return out;
    }

    typename H::Observable init_obs{};
    {
      AllocGuard guard;
      init_obs = std::as_const(machine).observe();
    }
    if (thread_forbidden_allocs() > 0) {
      out.code = kAllocForbidden;
      return out;
    }

    const std::size_t active = std::min(pool_threads_, w.threads.size());
    std::size_t max_thread_ops = 0;
    for (std::size_t t = 0; t < pool_threads_; ++t) {
      events_[t].clear();
      worker_forbidden_[t] = 0;
      if (t < active) {
        events_[t].reserve(w.threads[t].size());
        max_thread_ops = std::max(max_thread_ops, w.threads[t].size());
      }
    }

    SplitMix64 sched_rng(burst_seed);
    const bool multi_wave = (sched_rng.next_u64() % 10U) < 3U && max_thread_ops >= 4;
    const std::size_t wave_size = multi_wave ? ((sched_rng.next_u64() & 1U) == 0U ? 4U : 8U) : 0U;
    const std::size_t num_waves =
        multi_wave ? (max_thread_ops + wave_size - 1U) / wave_size : 0U;

    machine_ = &machine;
    workload_ = &w;
    active_threads_ = active;
    burst_seed_ = burst_seed;
    wave_size_ = wave_size;
    num_waves_ = num_waves;
    skew_mode_ = static_cast<std::uint32_t>(sched_rng.next_u64() % 3U);
    t0_ = std::chrono::steady_clock::now();

    start_barrier_.arrive_and_wait();
    end_barrier_.arrive_and_wait();

    machine_ = nullptr;
    workload_ = nullptr;

    std::uint64_t total_forbidden = 0;
    for (std::size_t t = 0; t < pool_threads_; ++t) total_forbidden += worker_forbidden_[t];
    if (total_forbidden > 0) {
      out.code = kAllocForbidden;
      return out;
    }

    if (!check_whitebox_invariants(std::as_const(machine))) {
      out.code = kInvariantFailed;
      return out;
    }

    typename H::Observable final_obs{};
    {
      AllocGuard guard;
      final_obs = std::as_const(machine).observe();
    }
    if (thread_forbidden_allocs() > 0) {
      out.code = kAllocForbidden;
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

    const auto lin = call_oracle_linearize(out.history, max_steps);
    if (lin.status != STYX_OK || lin.payload.empty()) {
      out.code = kOracleError;
    } else if (lin.verdict_tag == 0) {
      out.code = kPass;
    } else if (lin.verdict_tag == 1) {
      out.code = kMismatch;
    } else if (lin.verdict_tag == 2) {
      out.unknown = true;
    } else {
      out.code = kOracleError;
    }
    return out;
  }

 private:
  [[nodiscard]] std::uint64_t now_offset_ns() const noexcept {
    const auto now = std::chrono::steady_clock::now();
    if (now <= t0_) return 0;
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now - t0_).count());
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
      if (tid < active_threads_) {
        const auto& ops = workload_->threads[tid];
        auto& out_ev = events_[tid];
        if (n_waves == 0) {
          for (const auto& op : ops) {
            apply_jitter(rng, skew_shift);
            std::uint64_t inv = now_offset_ns();
            if (inv < prev_ret) inv = prev_ret;
            typename H::Response resp{};
            {
              BurstAllocScope scope(local_alloc);
              resp = machine_->step(op);
            }
            std::uint64_t ret = now_offset_ns();
            if (ret < inv) ret = inv;
            prev_ret = ret;
            out_ev.push_back(RecordedEvent<H>{inv, ret, op, std::move(resp)});
          }
        } else {
          std::size_t idx = 0;
          for (std::size_t wave = 0; wave < n_waves; ++wave) {
            const std::size_t end = std::min(ops.size(), idx + w_size);
            for (; idx < end; ++idx) {
              apply_jitter(rng, skew_shift);
              std::uint64_t inv = now_offset_ns();
              if (inv < prev_ret) inv = prev_ret;
              typename H::Response resp{};
              {
                BurstAllocScope scope(local_alloc);
                resp = machine_->step(ops[idx]);
              }
              std::uint64_t ret = now_offset_ns();
              if (ret < inv) ret = inv;
              prev_ret = ret;
              out_ev.push_back(RecordedEvent<H>{inv, ret, ops[idx], std::move(resp)});
            }
            wave_barrier_.arrive_and_wait();
          }
        }
      } else if (n_waves > 0) {
        for (std::size_t wave = 0; wave < n_waves; ++wave) wave_barrier_.arrive_and_wait();
      }

      worker_forbidden_[tid] = local_alloc.forbidden;
      g_in_worker = false;
      register_alloc_state(nullptr);
      end_barrier_.arrive_and_wait();
    }
  }

  std::size_t pool_threads_;
  SpinBarrier start_barrier_;
  SpinBarrier end_barrier_;
  SpinBarrier wave_barrier_;
  std::vector<std::thread> workers_;
  bool stop_ = false;
  Impl* machine_ = nullptr;
  const ConcurrentWorkload<H>* workload_ = nullptr;
  std::size_t active_threads_ = 0;
  std::uint64_t burst_seed_ = 0;
  std::size_t wave_size_ = 0;
  std::size_t num_waves_ = 0;
  std::uint32_t skew_mode_ = 0;
  std::chrono::steady_clock::time_point t0_{};
  std::vector<std::vector<RecordedEvent<H>>> events_;
  std::vector<std::uint64_t> worker_forbidden_;
};

[[nodiscard]] inline int replay_workload_out_of_process(const std::string& path, std::size_t num_threads,
                                                        std::size_t retries, std::uint64_t max_steps) {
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
  std::vector<char*> argv{self.data(), f_replay.data(), a_path.data(), f_threads.data(), a_threads.data(),
                          f_retries.data(), a_retries.data(), f_steps.data(), a_steps.data(), nullptr};
  pid_t pid = 0;
  const int rc = posix_spawn(&pid, self.c_str(), &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) return -1;
  int status = 0;
  if (waitpid(pid, &status, 0) != pid) return -1;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return 128 + WTERMSIG(status);
}

template <class H, class Impl>
class ConcurrentShrinker {
 public:
  ConcurrentShrinker(ConcurrentWorkload<H> work, Bytes initial_hist, int code, std::size_t pool_threads,
                     std::uint64_t max_steps, std::string scratch, WorkerPool<H, Impl>* pool)
      : best_(std::move(work)),
        best_hist_(std::move(initial_hist)),
        code_(code),
        pool_threads_(pool_threads),
        max_steps_(max_steps),
        scratch_(std::move(scratch)),
        pool_(pool),
        start_time_(std::chrono::steady_clock::now()) {}

  [[nodiscard]] const ConcurrentWorkload<H>& run() {
    for (int round = 0; round < 3 && !budget_exhausted(); ++round) {
      const Bytes before = encode_workload(best_);
      phase_ddmin();
      phase_drop_idle_threads();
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
  [[nodiscard]] bool budget_exhausted() const noexcept {
    if (is_in_process_shrinkable(code_)) return tried_ >= 400;
    const auto elapsed = std::chrono::steady_clock::now() - start_time_;
    return tried_ >= 120 || elapsed >= std::chrono::seconds(20);
  }

  bool accept(ConcurrentWorkload<H> cand) {
    if (budget_exhausted()) return false;
    ++tried_;
    if (is_in_process_shrinkable(code_) && pool_ != nullptr) {
      SplitMix64 retry_rng(cand.burst_seed ^ 0x517cc1b727220a95ULL);
      for (std::size_t r = 0; r < 24; ++r) {
        const std::uint64_t bseed = r == 0 ? cand.burst_seed : retry_rng.next_u64();
        const ConcurrentOutcome out = pool_->execute(cand, bseed, max_steps_, "");
        if (out.code == code_) {
          cand.burst_seed = bseed;
          best_ = std::move(cand);
          if (!out.history.empty()) best_hist_ = out.history;
          return true;
        }
      }
      return false;
    }
    write_file(scratch_, encode_workload(cand));
    if (replay_workload_out_of_process(scratch_, std::max(pool_threads_, cand.threads.size()), 8, max_steps_) ==
        code_) {
      best_ = std::move(cand);
      return true;
    }
    return false;
  }

  template <class T, class Rebuild>
  void shrink_bytes(const T& value, Rebuild rebuild) {
    Bytes bytes;
    append(bytes, value);
    for (std::size_t i = 0; i < bytes.size() && !budget_exhausted(); ++i) {
      std::uint32_t lo = 0;
      std::uint32_t hi = bytes[i];
      while (lo < hi && !budget_exhausted()) {
        const std::uint32_t mid = lo + (hi - lo) / 2;
        Bytes cand = bytes;
        cand[i] = static_cast<std::uint8_t>(mid);
        const auto decoded = decode_all<T>(cand);
        if (decoded && Ranges<T>::ok(*decoded) && rebuild(*decoded)) {
          bytes = cand;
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
  std::string scratch_;
  WorkerPool<H, Impl>* pool_;
  std::chrono::steady_clock::time_point start_time_;
  std::size_t tried_ = 0;
};

template <class H, class Impl>
int replay_history_file(const std::string& path, std::uint64_t max_steps) {
  const auto bytes = read_file(path);
  if (!bytes) return kUsage;
  const auto lin = call_oracle_linearize(*bytes, max_steps);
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
    std::printf("styx replay-history: unknown (step budget exhausted)\n");
    return kOracleError;
  }
  std::printf("styx replay-history: malformed history\n");
  return kOracleError;
}

template <class H, class Impl>
int replay_workload_file(const std::string& path, std::size_t num_threads, std::size_t retries,
                         std::uint64_t max_steps, const std::string& history_out) {
  const auto bytes = read_file(path);
  if (!bytes) return kUsage;
  const auto w = decode_workload<H>(*bytes);
  if (!w) return kUsage;
  const std::size_t threads = std::max(num_threads, w->threads.size());
  WorkerPool<H, Impl> pool(threads);
  SplitMix64 rng(w->burst_seed ^ 0x9e3779b97f4a7c15ULL);
  const std::size_t count = std::max<std::size_t>(1, retries);
  std::size_t unknown_count = 0;
  for (std::size_t r = 0; r < count; ++r) {
    const std::uint64_t bseed = r == 0 ? w->burst_seed : rng.next_u64();
    const ConcurrentOutcome out = pool.execute(*w, bseed, max_steps, "");
    if (out.unknown) {
      ++unknown_count;
      continue;
    }
    if (out.code != kPass) {
      if (!history_out.empty() && !out.history.empty()) write_file(history_out, out.history);
      std::printf("styx replay-workload: %s on attempt %zu\n", verdict_name(out.code), r + 1);
      return out.code;
    }
  }
  if (unknown_count == count) {
    std::fprintf(stderr, "styx replay-workload: all %zu attempt(s) hit the linearizability step limit (%llu)\n",
                 count, static_cast<unsigned long long>(max_steps));
    return kOracleError;
  }
  return kPass;
}

template <class H, class Impl>
int shrink_workload_and_report(const std::string& work_path, const std::string& history_out,
                               std::size_t num_threads, std::uint64_t max_steps) {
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
  const std::size_t threads = std::max(num_threads, orig->threads.size());
  const int code = replay_workload_out_of_process(scratch, threads, 8, max_steps);
  if (code <= kPass || code == kOracleError || code == kUsage) {
    if (code == kOracleError || code == kUsage) {
      std::fprintf(stderr, "styx shrink: concurrent replay returned non-shrinkable status %d\n", code);
    } else {
      std::fprintf(stderr, "styx shrink: concurrent failure did not reproduce out of process\n");
    }
    std::remove(scratch.c_str());
    return code == kOracleError || code == kUsage ? code : kMismatch;
  }
  ConcurrentWorkload<H> seed_orig = *orig;
  std::unique_ptr<WorkerPool<H, Impl>> pool;
  Bytes init_hist;
  if (is_in_process_shrinkable(code)) {
    pool = std::make_unique<WorkerPool<H, Impl>>(threads);
    SplitMix64 retry_rng(orig->burst_seed ^ 0x517cc1b727220a95ULL);
    for (std::size_t r = 0; r < 24; ++r) {
      const std::uint64_t bseed = r == 0 ? orig->burst_seed : retry_rng.next_u64();
      const auto out = pool->execute(*orig, bseed, max_steps, "");
      if (out.code == code) {
        seed_orig.burst_seed = bseed;
        if (!out.history.empty()) init_hist = out.history;
        break;
      }
    }
  }
  ConcurrentShrinker<H, Impl> shrinker(seed_orig, init_hist, code, threads, max_steps, scratch, pool.get());
  const ConcurrentWorkload<H>& best = shrinker.run();
  write_file(min_work, encode_workload(best));
  if (!history_out.empty() && !shrinker.best_history().empty()) write_file(history_out, shrinker.best_history());
  std::remove(scratch.c_str());
  std::printf("styx shrink: exit %d, %zu ops -> shrunk to %zu op(s) across %zu thread(s) after %zu candidates\n", code,
              orig->total_ops(), best.total_ops(), best.threads.size(), shrinker.candidates());
  return code;
}

template <class H, class Impl>
int run_concurrent_check(std::uint64_t seed, std::uint64_t runs, std::uint64_t max_ops, std::size_t num_threads,
                         std::uint64_t max_steps, const std::string& work_path, const std::string& hist_path) {
  WorkerPool<H, Impl> pool(num_threads);
  SplitMix64 rng(seed);
  std::uint64_t unknown_count = 0;
  std::uint64_t executed = 0;
  for (std::uint64_t run = 0; run < runs; ++run) {
    const auto w = arbitrary_workload<H, Impl>(rng, num_threads, static_cast<std::size_t>(max_ops));
    if (!w) {
      if (!work_path.empty()) std::remove(work_path.c_str());
      std::fprintf(stderr, "styx: fewer than 2 threads accept any Op under allows_op for --threads %zu\n", num_threads);
      return kUsage;
    }
    ++executed;
    const ConcurrentOutcome out = pool.execute(*w, w->burst_seed, max_steps, work_path);
    if (out.unknown) {
      ++unknown_count;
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
    ConcurrentShrinker<H, Impl> shrinker(*w, out.history, out.code, num_threads, max_steps, scratch, &pool);
    const ConcurrentWorkload<H>& best = shrinker.run();
    if (!min_work.empty()) write_file(min_work, encode_workload(best));
    if (!min_hist.empty() && !shrinker.best_history().empty()) write_file(min_hist, shrinker.best_history());
    std::printf("styx shrink: exit %d, %zu ops -> shrunk to %zu op(s) across %zu thread(s) after %zu candidates\n",
                out.code, w->total_ops(), best.total_ops(), best.threads.size(), shrinker.candidates());
    return out.code;
  }
  if (!work_path.empty()) std::remove(work_path.c_str());
  if (executed > 0 && (unknown_count == executed || unknown_count * 10 > executed)) {
    std::fprintf(stderr,
                 "styx check: %llu/%llu concurrent histories hit the linearizability step limit (%llu); "
                 "lower --max-ops or raise --linearize-steps\n",
                 static_cast<unsigned long long>(unknown_count), static_cast<unsigned long long>(executed),
                 static_cast<unsigned long long>(max_steps));
    return kOracleError;
  }
  std::printf("styx check: %llu concurrent runs (%zu threads), %s is linearizable against the Lean oracle\n",
              static_cast<unsigned long long>(executed - unknown_count), num_threads, std::string(H::name).c_str());
  if (unknown_count > 0) {
    std::printf("styx check: %llu run(s) skipped at step budget\n", static_cast<unsigned long long>(unknown_count));
  }
  return kPass;
}

}
