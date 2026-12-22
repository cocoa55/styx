#pragma once

#include "styx_ffi_bridge.h"

#include <fcntl.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cxxabi.h>
#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <functional>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

#if defined(STYX_SANITIZED)
#include <sanitizer/allocator_interface.h>
#include <sanitizer/common_interface_defs.h>
#endif

extern "C" char** environ;

namespace styx::check {

using Bytes = std::vector<std::uint8_t>;
using Segments = std::vector<Bytes>;

inline constexpr int kPass = 0;
inline constexpr int kMismatch = 1;
inline constexpr int kOracleError = 2;
inline constexpr int kInvariantFailed = 4;
inline constexpr int kAllocForbidden = 5;
inline constexpr int kDeadlock = 6;
inline constexpr int kUnknown = 7;
inline constexpr int kCrash = 79;
inline constexpr int kOracleCrash = 80;
inline constexpr int kUsage = 64;

inline volatile std::sig_atomic_t g_in_oracle = 0;

struct OracleScope {
  OracleScope() noexcept { g_in_oracle = 1; }
  OracleScope(const OracleScope&) = delete;
  OracleScope& operator=(const OracleScope&) = delete;
  ~OracleScope() { g_in_oracle = 0; }
};

inline volatile std::sig_atomic_t g_in_module_init = 0;

inline void oracle_runtime_init() {
  {
    const OracleScope scope;
    g_in_module_init = 1;
    styx_oracle_runtime_init();
    g_in_module_init = 0;
  }
}

struct AllocGuardState {
  int depth = 0;
  std::uint64_t forbidden = 0;
};

inline pthread_key_t g_alloc_key{};
inline std::atomic<bool> g_alloc_key_ready{false};
inline thread_local bool g_in_worker = false;

[[nodiscard]] inline AllocGuardState* current_alloc_state() noexcept {
  if (!g_alloc_key_ready.load(std::memory_order_acquire)) return nullptr;
  return static_cast<AllocGuardState*>(pthread_getspecific(g_alloc_key));
}

inline void register_alloc_state(AllocGuardState* st) noexcept {
  if (g_alloc_key_ready.load(std::memory_order_acquire)) {
    static_cast<void>(pthread_setspecific(g_alloc_key, st));
  }
}

[[nodiscard]] inline AllocGuardState& ensure_thread_alloc_state() noexcept {
  static thread_local AllocGuardState st;
  if (g_alloc_key_ready.load(std::memory_order_acquire) && pthread_getspecific(g_alloc_key) == nullptr) {
    static_cast<void>(pthread_setspecific(g_alloc_key, &st));
  }
  return st;
}

inline void on_forbidden_malloc(const volatile void*, std::size_t) noexcept {
  if (AllocGuardState* st = current_alloc_state()) {
    if (st->depth > 0) ++st->forbidden;
  }
}

inline void on_forbidden_free(const volatile void*) noexcept {}

inline void install_alloc_hook_once() {
#if defined(STYX_SANITIZED) && defined(STYX_FORBID_ALLOCS)
  static const bool installed = [] {
    if (pthread_key_create(&g_alloc_key, nullptr) != 0) return false;
    g_alloc_key_ready.store(true, std::memory_order_release);
    return __sanitizer_install_malloc_and_free_hooks(on_forbidden_malloc, on_forbidden_free) == 1;
  }();
  static_cast<void>(installed);
#endif
}

struct AllocGuard {
  AllocGuard() noexcept {
#if defined(STYX_FORBID_ALLOCS)
    AllocGuardState& st = ensure_thread_alloc_state();
    st.forbidden = 0;
    ++st.depth;
#endif
  }
  ~AllocGuard() noexcept {
#if defined(STYX_FORBID_ALLOCS)
    --ensure_thread_alloc_state().depth;
#endif
  }
  AllocGuard(const AllocGuard&) = delete;
  AllocGuard& operator=(const AllocGuard&) = delete;
};

[[nodiscard]] inline std::uint64_t thread_forbidden_allocs() noexcept {
  if (const AllocGuardState* st = current_alloc_state()) return st->forbidden;
  return 0;
}

template <class Impl>
[[nodiscard]] bool check_whitebox_invariants(const Impl& machine) {
  if constexpr (requires(const Impl& m) { { m.check_invariants() } -> std::same_as<bool>; }) {
    return machine.check_invariants();
  }
  return true;
}

[[nodiscard]] inline const char* verdict_name(int code) noexcept {
  switch (code) {
    case kMismatch: return "divergence";
    case kInvariantFailed: return "white-box invariant violation";
    case kAllocForbidden: return "forbidden hot-path allocation";
    case kDeadlock: return "deadlock or hang";
    case kOracleError: return "oracle error";
    case kUnknown: return "linearizability step budget exhausted";
    case kOracleCrash: return "Lean oracle crash";
    case 76: return "data race";
    default: return "failure";
  }
}

[[nodiscard]] inline bool is_in_process_shrinkable(int code) noexcept {
  return code == kMismatch || code == kInvariantFailed || code == kAllocForbidden;
}

class ValuePool {
 public:
  void reset_pool() noexcept {
    len_ = 0;
    cursor_ = 0;
  }

  void pool_remember(std::uint64_t v) noexcept {
    pool_[cursor_] = v;
    cursor_ = (cursor_ + 1U) % pool_.size();
    if (len_ < pool_.size()) ++len_;
  }

  template <class R>
  [[nodiscard]] std::optional<std::uint64_t> pick_from(R& rng) const noexcept {
    if (len_ == 0U) return std::nullopt;
    return pool_[static_cast<std::size_t>(rng.next_u64() % len_)];
  }

 private:
  std::array<std::uint64_t, 8> pool_{};
  std::size_t len_ = 0;
  std::size_t cursor_ = 0;
};

class SplitMix64 : public ValuePool {
 public:
  explicit SplitMix64(std::uint64_t seed) noexcept : state_(seed) {}

  std::uint64_t next_u64() noexcept {
    std::uint64_t z = (state_ += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31U);
  }

  [[nodiscard]] std::optional<std::uint64_t> pool_pick() noexcept { return pick_from(*this); }

 private:
  std::uint64_t state_;
};

class ByteRng : public ValuePool {
 public:
  explicit ByteRng(std::span<const std::uint8_t> bytes) noexcept : bytes_(bytes) {}

  std::uint64_t next_u64() noexcept {
    std::uint64_t v = 0;
    for (unsigned i = 0; i < 8U && pos_ < bytes_.size(); ++i) {
      v |= static_cast<std::uint64_t>(bytes_[pos_++]) << (8U * i);
    }
    return v;
  }

  [[nodiscard]] std::optional<std::uint64_t> pool_pick() noexcept { return pick_from(*this); }

  [[nodiscard]] bool exhausted() const noexcept { return pos_ >= bytes_.size(); }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t pos_ = 0;
};

template <class H>
struct Trace {
  typename H::Config config{};
  std::vector<typename H::Op> ops;
};

template <class T>
void append(Bytes& out, const T& value) {
  Codec<T>::encode(out, value);
}

template <class H>
[[nodiscard]] Bytes encode_trace(const Trace<H>& trace) {
  Bytes out;
  append(out, trace.config);
  for (const auto& op : trace.ops) append(out, op);
  return out;
}

template <class H>
[[nodiscard]] std::optional<Trace<H>> decode_trace(std::span<const std::uint8_t> bytes) {
  ByteCursor in(bytes);
  auto config = Codec<typename H::Config>::decode(in);
  if (!config) return std::nullopt;
  Trace<H> trace{*config, {}};
  while (!in.at_end()) {
    auto op = Codec<typename H::Op>::decode(in);
    if (!op) return std::nullopt;
    trace.ops.push_back(*op);
  }
  return trace;
}

template <class H, class R>
[[nodiscard]] Trace<H> arbitrary_trace(R& rng, std::size_t max_ops) {
  if constexpr (requires(R& r) { r.reset_pool(); }) rng.reset_pool();
  Trace<H> trace{Codec<typename H::Config>::arbitrary(rng), {}};
  const std::size_t n = max_ops == 0 ? 0 : static_cast<std::size_t>(rng.next_u64() % (max_ops + 1));
  for (std::size_t i = 0; i < n; ++i) trace.ops.push_back(Codec<typename H::Op>::arbitrary(rng));
  return trace;
}

struct ImplRun {
  Segments segs;
  int fault = kPass;
  std::size_t fault_step = 0;
};

template <class H, class Impl, class Sink>
[[nodiscard]] ImplRun run_impl_checked(const Trace<H>& trace, Sink sink) {
  ImplRun out;
  Bytes head;
  auto created = Impl::create(trace.config);
  if (!created) {
    head.push_back(1);
    append(head, created.error());
    sink(head);
    out.segs.push_back(std::move(head));
    return out;
  }
  Impl& machine = *created;
  if (!check_whitebox_invariants(std::as_const(machine))) {
    out.fault = kInvariantFailed;
    out.fault_step = 0;
    return out;
  }
  head.push_back(0);
  typename H::Observable obs0{};
  {
    AllocGuard guard;
    obs0 = std::as_const(machine).observe();
  }
  if (thread_forbidden_allocs() > 0) {
    out.fault = kAllocForbidden;
    out.fault_step = 0;
    return out;
  }
  append(head, obs0);
  sink(head);
  out.segs.push_back(std::move(head));
  for (std::size_t i = 0; i < trace.ops.size(); ++i) {
    const auto& op = trace.ops[i];
    typename H::Response resp{};
    typename H::Observable obs{};
    {
      AllocGuard guard;
      resp = machine.step(op);
      obs = std::as_const(machine).observe();
    }
    if (thread_forbidden_allocs() > 0) {
      out.fault = kAllocForbidden;
      out.fault_step = i + 1;
      return out;
    }
    if (!check_whitebox_invariants(std::as_const(machine))) {
      out.fault = kInvariantFailed;
      out.fault_step = i + 1;
      return out;
    }
    Bytes seg;
    append(seg, resp);
    append(seg, obs);
    sink(seg);
    out.segs.push_back(std::move(seg));
  }
  return out;
}

template <class H, class Impl, class Sink>
[[nodiscard]] Segments run_impl(const Trace<H>& trace, Sink sink) {
  return run_impl_checked<H, Impl>(trace, std::move(sink)).segs;
}

template <class H, class Impl>
[[nodiscard]] Segments run_impl(const Trace<H>& trace) {
  return run_impl<H, Impl>(trace, [](const Bytes&) {});
}

class OracleHandle {
 public:
  OracleHandle() = default;
  OracleHandle(const OracleHandle&) = delete;
  OracleHandle& operator=(const OracleHandle&) = delete;
  ~OracleHandle() {
    if (live_) {
      const OracleScope scope;
      styx_oracle_free(handle_);
    }
  }

  std::int32_t init(const Bytes& cfg) {
    const OracleScope scope;
    const std::int32_t status = styx_oracle_init(cfg.data(), cfg.size(), &handle_);
    live_ = status == STYX_OK || status == STYX_INIT_REJECTED;
    return status;
  }

  std::int32_t step(const Bytes& op, Bytes& out) {
    return call(out, [&](std::uint8_t* buf, std::size_t* len) {
      return styx_oracle_step(handle_, op.data(), op.size(), buf, len);
    });
  }

  [[nodiscard]] bool silent(const Bytes& op) const {
    const OracleScope scope;
    std::int32_t out = 0;
    return styx_oracle_silent(handle_, op.data(), op.size(), &out) == STYX_OK && out != 0;
  }

  std::int32_t observe(Bytes& out) {
    return call(out, [&](std::uint8_t* buf, std::size_t* len) { return styx_oracle_observe(handle_, buf, len); });
  }

  template <class F>
  static std::int32_t call(Bytes& out, F f) {
    Bytes buf(64);
    for (;;) {
      std::size_t len = buf.size();
      std::int32_t status = 0;
      {
        const OracleScope scope;
        status = f(buf.data(), &len);
      }
      if (status == STYX_ERR_BUF_TOO_SMALL && len > buf.size()) {
        buf.resize(len);
        continue;
      }
      if (status == STYX_OK) out.insert(out.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(len));
      return status;
    }
  }


 private:
  std::uint64_t handle_ = 0;
  bool live_ = false;
};

[[nodiscard]] inline Bytes spec_input(const Bytes& op) {
  if (g_in_worker) {
    std::fputs("styx: spec_input() cannot be called from concurrent worker threads\n", stderr);
    std::_Exit(kOracleError);
  }
  oracle_runtime_init();
  AllocGuardState* st = current_alloc_state();
  const int depth = st != nullptr ? st->depth : 0;
  if (st != nullptr) st->depth = 0;
  Bytes out;
  const std::int32_t status = OracleHandle::call(out, [&](std::uint8_t* buf, std::size_t* len) {
    return styx_oracle_input(op.data(), op.size(), buf, len);
  });
  if (st != nullptr) st->depth = depth;
  if (status != STYX_OK) {
    std::fputs("styx: the adapter called spec_input(), but the spec has no SpecInput instance for its Op type\n", stderr);
    std::_Exit(kOracleError);
  }
  return out;
}

template <class H>
[[nodiscard]] std::optional<Segments> run_oracle(const Trace<H>& trace) {
  oracle_runtime_init();
  Segments segs;
  OracleHandle oracle;
  Bytes cfg;
  append(cfg, trace.config);
  const std::int32_t status = oracle.init(cfg);
  if (status != STYX_OK && status != STYX_INIT_REJECTED) return std::nullopt;
  Bytes head{status == STYX_OK ? std::uint8_t{0} : std::uint8_t{1}};
  if (oracle.observe(head) != STYX_OK) return std::nullopt;
  segs.push_back(std::move(head));
  if (status == STYX_INIT_REJECTED) return segs;
  for (const auto& op : trace.ops) {
    Bytes encoded;
    append(encoded, op);
    Bytes seg;
    if (oracle.step(encoded, seg) != STYX_OK || oracle.observe(seg) != STYX_OK) return std::nullopt;
    segs.push_back(std::move(seg));
  }
  return segs;
}

#ifdef STYX_COMPARE_IMPLS
template <class H>
inline constexpr bool kSilentApplies = false;
#else
template <class H>
inline constexpr bool kSilentApplies = H::spec_can_be_silent;
#endif

template <class H>
[[nodiscard]] bool silent_at(const Trace<H>& trace, std::size_t step) {
  if constexpr (kSilentApplies<H>) {
    if (step == 0 || step > trace.ops.size()) return false;
    OracleHandle oracle;
    Bytes cfg;
    append(cfg, trace.config);
    if (oracle.init(cfg) != STYX_OK) return false;
    for (std::size_t i = 0; i < step; ++i) {
      Bytes op;
      append(op, trace.ops[i]);
      if (i + 1 == step) return oracle.silent(op);
      Bytes out;
      if (oracle.step(op, out) != STYX_OK) return false;
    }
  }
  return false;
}

struct Verdict {
  int code = kPass;
  std::size_t step = 0;
  std::string cls;
  bool undocumented = false;
  bool refused = false;
};

[[nodiscard]] inline std::string join(const std::vector<std::string>& parts) {
  std::string out;
  for (const auto& part : parts) out += (out.empty() ? "" : ", ") + part;
  return out;
}

template <class T>
[[nodiscard]] bool diff_next(const char* root, ByteCursor& spec, ByteCursor& impl, std::vector<std::string>& out) {
  const auto want = Codec<T>::decode(spec);
  const auto got = Codec<T>::decode(impl);
  if (!want || !got) return false;
  Diff<T>::of(root, *want, *got, out);
  return true;
}

template <class H>
[[nodiscard]] std::string describe_head(const Bytes& spec, const Bytes& impl) {
  if (spec.empty() || impl.empty()) return "init";
  if (spec[0] != impl[0]) return spec[0] == 0 ? "init (spec accepts, impl rejects)" : "init (spec rejects, impl accepts)";
  ByteCursor want(std::span<const std::uint8_t>(spec).subspan(1));
  ByteCursor got(std::span<const std::uint8_t>(impl).subspan(1));
  std::vector<std::string> fields;
  static_cast<void>(spec[0] == 0 ? diff_next<typename H::Observable>("observe", want, got, fields)
                                 : diff_next<typename H::InitError>("error", want, got, fields));
  return "init: " + join(fields);
}

template <class H>
[[nodiscard]] std::string op_label(const Trace<H>& trace, std::size_t step) {
  if (step == 0 || step > trace.ops.size()) return "init";
  return Label<typename H::Op>::of(trace.ops[step - 1]);
}

template <class H>
[[nodiscard]] std::string describe_step(const Trace<H>& trace, std::size_t step, const Bytes& spec, const Bytes& impl) {
  ByteCursor want(spec);
  ByteCursor got(impl);
  std::vector<std::string> fields;
  static_cast<void>(diff_next<typename H::Response>("response", want, got, fields) &&
                    diff_next<typename H::Observable>("observe", want, got, fields));
  return op_label(trace, step) + ": " + join(fields);
}

template <class H>
[[nodiscard]] Verdict fault_at(const Trace<H>& trace, int code, std::size_t step) {
  return {code, step, op_label(trace, step) + ": " + verdict_name(code)};
}

inline Bytes g_current;
inline std::string g_artifact;

inline void write_file(const std::string& path, const Bytes& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

[[nodiscard]] inline std::optional<Bytes> read_file(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

inline void dump_current() {
  if (g_artifact.empty()) return;
  const int fd = ::open(g_artifact.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) return;
  std::size_t off = 0;
  while (off < g_current.size()) {
    const ssize_t n = ::write(fd, g_current.data() + off, g_current.size() - off);
    if (n <= 0) break;
    off += static_cast<std::size_t>(n);
  }
  ::close(fd);
}

inline void write_stderr(std::string_view msg) noexcept {
  std::size_t off = 0;
  while (off < msg.size()) {
    const ssize_t n = ::write(STDERR_FILENO, msg.data() + off, msg.size() - off);
    if (n <= 0) return;
    off += static_cast<std::size_t>(n);
  }
}

[[noreturn]] inline void crash_exit() {
  dump_current();
  if (g_in_module_init != 0) {
    write_stderr(
        "styx: the Lean oracle crashed while loading the spec module. Lean computes constants (values with no inputs) "
        "at load time, so a constant that recurses too deeply crashes every run. Make it depend on the state or op.\n");
    ::_exit(kOracleCrash);
  }
  if (g_in_oracle != 0) {
    write_stderr("styx: the Lean oracle crashed (a spec bug, such as unbounded recursion; not the implementation)\n");
    ::_exit(kOracleCrash);
  }
  ::_exit(kCrash);
}

inline void on_sanitizer_death() {
  if (g_in_oracle != 0) crash_exit();
  dump_current();
}

inline void on_abort(int sig) {
  static_cast<void>(sig);
  crash_exit();
}


inline void on_terminate() {
  if (const std::exception_ptr ep = std::current_exception()) {
    try {
      std::rethrow_exception(ep);
    } catch (const std::exception& e) {
      int status = 0;
      const std::unique_ptr<char, decltype(&std::free)> name(
          abi::__cxa_demangle(typeid(e).name(), nullptr, nullptr, &status), &std::free);
      std::fprintf(stderr, "styx: implementation threw %s: %s\n", status == 0 && name != nullptr ? name.get() : typeid(e).name(),
                   e.what());
    } catch (...) {
      std::fprintf(stderr, "styx: implementation threw a non-std exception\n");
    }
  } else {
    std::fprintf(stderr, "styx: std::terminate called\n");
  }
  crash_exit();
}

inline void install_crash_handlers() {
  std::set_terminate(on_terminate);
  struct sigaction sa {};
  sa.sa_handler = on_abort;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGABRT, &sa, nullptr);
  sigaction(SIGILL, &sa, nullptr);
  sigaction(SIGTRAP, &sa, nullptr);
}

[[nodiscard]] inline Verdict mismatch(std::size_t step, std::string cls, bool undocumented) {
  return {undocumented ? kPass : kMismatch, step, std::move(cls), undocumented};
}

template <class H, class Impl>
[[nodiscard]] Verdict judge_relational(const Trace<H>& trace) {
  oracle_runtime_init();
  OracleHandle oracle;
  Bytes cfg;
  append(cfg, trace.config);
  const std::int32_t status = oracle.init(cfg);
  if (status != STYX_OK && status != STYX_INIT_REJECTED) return {kOracleError, 0, {}};
  Bytes expected_head{status == STYX_OK ? std::uint8_t{0} : std::uint8_t{1}};
  if (oracle.observe(expected_head) != STYX_OK) return {kOracleError, 0, {}};

  auto created = Impl::create(trace.config);
  if (!created) {
    Bytes actual_head{1};
    append(actual_head, created.error());
    if (actual_head == expected_head) return {kPass, 0, {}, false, true};
    return {kMismatch, 0, describe_head<H>(expected_head, actual_head)};
  }
  if (status != STYX_OK) return {kMismatch, 0, describe_head<H>(expected_head, Bytes{0})};

  Impl& machine = *created;
  if (!check_whitebox_invariants(std::as_const(machine))) return fault_at(trace, kInvariantFailed, 0);
  typename H::Observable obs0{};
  {
    AllocGuard guard;
    obs0 = std::as_const(machine).observe();
  }
  if (thread_forbidden_allocs() > 0) return fault_at(trace, kAllocForbidden, 0);
  Bytes actual_head{0};
  append(actual_head, obs0);
  if (actual_head != expected_head) return {kMismatch, 0, describe_head<H>(expected_head, actual_head)};

  for (std::size_t i = 0; i < trace.ops.size(); ++i) {
    const auto& op = trace.ops[i];
    typename H::Response resp{};
    typename H::Observable obs{};
    {
      AllocGuard guard;
      resp = machine.step(op);
      obs = std::as_const(machine).observe();
    }
    if (thread_forbidden_allocs() > 0) return fault_at(trace, kAllocForbidden, i + 1);
    if (!check_whitebox_invariants(std::as_const(machine))) return fault_at(trace, kInvariantFailed, i + 1);

    Bytes payload;
    append(payload, op);
    bool silent = false;
    if constexpr (kSilentApplies<H>) silent = oracle.silent(payload);
    append(payload, resp);
    Bytes verdict;
    if (oracle.step(payload, verdict) != STYX_OK) return {kOracleError, i + 1, {}};
    if (verdict.size() != 1 || verdict[0] != 1) {
      return mismatch(i + 1, op_label(trace, i + 1) + ": response rejected (impl " + Sketch<typename H::Response>::of(resp) + ")",
                      silent);
    }

    Bytes expected_obs;
    if (oracle.observe(expected_obs) != STYX_OK) return {kOracleError, i + 1, {}};
    Bytes actual_obs;
    append(actual_obs, obs);
    if (actual_obs != expected_obs) {
      std::vector<std::string> fields;
      ByteCursor want(expected_obs);
      ByteCursor got(actual_obs);
      static_cast<void>(diff_next<typename H::Observable>("observe", want, got, fields));
      return mismatch(i + 1, op_label(trace, i + 1) + ": " + join(fields), silent);
    }
  }
  return {};
}

template <class H, class Impl>
[[nodiscard]] Verdict judge(const Trace<H>& trace) {
  install_alloc_hook_once();
  g_current = encode_trace(trace);
  if constexpr (requires { H::relational; }) {
    if constexpr (H::relational) {
      return judge_relational<H, Impl>(trace);
    }
  }
  const auto oracle = run_oracle(trace);
  if (!oracle) return {kOracleError, 0, {}};
  const ImplRun impl = run_impl_checked<H, Impl>(trace, [](const Bytes&) {});
  if (impl.fault != kPass) return fault_at(trace, impl.fault, impl.fault_step);
  const std::size_t n = std::min(impl.segs.size(), oracle->size());
  for (std::size_t i = 0; i < n; ++i) {
    if (impl.segs[i] == (*oracle)[i]) continue;
    if (i == 0) return {kMismatch, 0, describe_head<H>((*oracle)[0], impl.segs[0])};
    return mismatch(i, describe_step(trace, i, (*oracle)[i], impl.segs[i]), silent_at(trace, i));
  }
  if (impl.segs.size() != oracle->size()) return {kMismatch, n, op_label(trace, n) + ": stopped early"};
  return {kPass, 0, {}, false, !(*oracle)[0].empty() && (*oracle)[0][0] == 1U};
}

inline std::string hex(const Bytes& bytes) {
  std::string out;
  constexpr std::string_view digits = "0123456789abcdef";
  for (const std::uint8_t b : bytes) {
    out.push_back(digits[b >> 4U]);
    out.push_back(digits[b & 0xfU]);
  }
  return out;
}

[[nodiscard]] inline std::string self_executable_path() {
#if defined(__APPLE__)
  std::uint32_t size = 0;
  static_cast<void>(_NSGetExecutablePath(nullptr, &size));
  std::string path(size, '\0');
  if (_NSGetExecutablePath(path.data(), &size) == 0) {
    path.resize(std::char_traits<char>::length(path.c_str()));
    return path;
  }
  return {};
#else
  return "/proc/self/exe";
#endif
}

[[nodiscard]] inline int replay_out_of_process(const std::string& path) {
  posix_spawn_file_actions_t actions{};
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
  std::string self = self_executable_path();
  std::string flag = "--replay-trace";
  std::string arg = path;
  std::vector<char*> argv{self.data(), flag.data(), arg.data(), nullptr};
  pid_t pid = 0;
  const int rc = posix_spawn(&pid, self.c_str(), &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) return -1;
  int status = 0;
  if (waitpid(pid, &status, 0) != pid) return -1;
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return 128 + WTERMSIG(status);
}

inline std::vector<Bytes> g_known_ops;

class KnownClasses {
 public:
  KnownClasses() {
    const char* listed = std::getenv("STYX_KNOWN_CLASSES");
    if (listed == nullptr) return;
    std::istringstream in(listed);
    for (std::string cls; std::getline(in, cls);) hits_.try_emplace(cls, 0);
  }

  [[nodiscard]] bool skip(const Verdict& v) {
    const auto at = is_in_process_shrinkable(v.code) ? hits_.find(v.cls) : hits_.end();
    if (at == hits_.end()) return false;
    ++at->second;
    return true;
  }

  template <class Index>
  void list_in(Index& index) const {
    for (const auto& [cls, hits] : hits_) index.record_known(cls);
  }

  KnownClasses(const KnownClasses&) = delete;
  KnownClasses& operator=(const KnownClasses&) = delete;
  KnownClasses(KnownClasses&&) = delete;
  KnownClasses& operator=(KnownClasses&&) = delete;

  ~KnownClasses() {
    for (const auto& [cls, hits] : hits_) {
      std::printf("styx check: %llu traces skipped by --known-class: %s\n", static_cast<unsigned long long>(hits), cls.c_str());
    }
  }

 private:
  std::map<std::string, std::uint64_t> hits_;
};

class Progress {
 public:
  explicit Progress(std::uint64_t runs) : runs_(runs) {}

  void count(const Verdict& v) { refused_ += v.refused ? 1U : 0U; }

  void report() const {
    if (refused_ == 0) return;
    std::printf("styx check: %llu traces were refused at setup, so none of their actions ran\n",
                static_cast<unsigned long long>(refused_));
  }

  void at(std::uint64_t run, std::uint64_t failing) {
    const auto now = std::chrono::steady_clock::now();
    if (now - shown_ < std::chrono::minutes(1)) return;
    shown_ = now;
    std::fprintf(stderr, "styx check: %llu of %llu traces after %lld min, %llu failures\n", static_cast<unsigned long long>(run),
                 static_cast<unsigned long long>(runs_),
                 static_cast<long long>(std::chrono::duration_cast<std::chrono::minutes>(now - start_).count()),
                 static_cast<unsigned long long>(failing));
  }

 private:
  std::uint64_t runs_;
  std::uint64_t refused_ = 0;
  std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
  std::chrono::steady_clock::time_point shown_ = start_;
};

template <class H>
void load_known_failures() {
  const char* dirs = std::getenv("STYX_KNOWN");
  if (dirs == nullptr) return;
  const std::string_view all(dirs);
  for (std::size_t start = 0; start <= all.size();) {
    const std::size_t end = std::min(all.find(':', start), all.size());
    const std::string dir(all.substr(start, end - start));
    start = end + 1;
    if (dir.empty()) continue;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
      const std::string name = entry.path().filename().string();
      if (!name.ends_with(".trace.min")) continue;
      const auto bytes = read_file(entry.path().string());
      if (!bytes) continue;
      const auto trace = decode_trace<H>(*bytes);
      if (trace) g_known_ops.push_back(*bytes);
    }
  }
}

template <class H, class Impl>
class Shrinker {
 public:
  Shrinker(Trace<H> trace, int code, std::string scratch, std::string cls = {})
      : best_(std::move(trace)), code_(code), scratch_(std::move(scratch)), cls_(std::move(cls)) {}

  Shrinker(Trace<H> trace, std::function<bool(const Trace<H>&)> keeps)
      : best_(std::move(trace)), code_(kCrash), keeps_(std::move(keeps)) {}

  [[nodiscard]] const Trace<H>& run(std::size_t divergence) {
    phase_truncate(divergence);
    for (int round = 0; round < 4; ++round) {
      const Bytes before = encode_trace(best_);
      phase_config();
      phase_ddmin();
      phase_structure();
      phase_payloads();
      if (encode_trace(best_) == before) break;
    }
    return best_;
  }

  void on_other_failure(std::function<void(const Trace<H>&, const std::string&)> report) { other_ = std::move(report); }

  void save_progress_to(std::string path) { progress_ = std::move(path); }

  [[nodiscard]] std::size_t candidates() const noexcept { return tried_; }

 private:
  bool fails(const Trace<H>& t) {
    ++tried_;
    if (keeps_) return keeps_(t);
    if (is_in_process_shrinkable(code_)) {
      const Verdict v = judge<H, Impl>(t);
      if (v.code == code_ && (cls_.empty() || v.cls == cls_)) return true;
      if (other_ && is_in_process_shrinkable(v.code)) other_(t, v.cls);
      return false;
    }
    write_file(scratch_, encode_trace(t));
    const int code = replay_out_of_process(scratch_);
    if (code == code_) return true;
    if (other_ && code != kPass) {
      other_(t, is_in_process_shrinkable(code) ? judge<H, Impl>(t).cls : "exit " + std::to_string(code));
    }
    return false;
  }

  bool accept(const Trace<H>& t) {
    if (!fails(t)) return false;
    best_ = t;
    if (!progress_.empty()) write_file(progress_, encode_trace(best_));
    return true;
  }

  void phase_truncate(std::size_t divergence) {
    if (is_in_process_shrinkable(code_)) {
      if (divergence < best_.ops.size()) {
        Trace<H> t = best_;
        t.ops.resize(divergence);
        static_cast<void>(accept(t));
      }
      return;
    }
    std::size_t lo = 0;
    std::size_t hi = best_.ops.size();
    while (lo < hi) {
      const std::size_t mid = lo + (hi - lo) / 2;
      Trace<H> t = best_;
      t.ops.resize(mid);
      if (fails(t)) {
        hi = mid;
      } else {
        lo = mid + 1;
      }
    }
    Trace<H> t = best_;
    t.ops.resize(lo);
    static_cast<void>(accept(t));
  }

  template <class T, class Rebuild>
  void shrink_bytes(const T& value, Rebuild rebuild) {
    Bytes bytes;
    append(bytes, value);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
      if (bytes[i] == 0) continue;
      std::uint32_t lo = 0;
      std::uint32_t hi = bytes[i];
      {
        Bytes cand = bytes;
        cand[i] = 0;
        const auto decoded = decode_all<T>(cand);
        if (decoded && Ranges<T>::ok(*decoded) && rebuild(*decoded)) {
          bytes = cand;
          continue;
        }
        lo = 1;
      }
      while (lo < hi) {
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

  void phase_config() {
    shrink_bytes(best_.config, [this](const typename H::Config& c) {
      Trace<H> t = best_;
      t.config = c;
      return accept(t);
    });
  }

  void phase_ddmin() {
    std::size_t n = 2;
    while (best_.ops.size() >= 2) {
      const std::size_t len = best_.ops.size();
      const std::size_t chunk = (len + n - 1) / n;
      bool reduced = false;
      for (std::size_t start = 0; start < len && !reduced; start += chunk) {
        Trace<H> t = best_;
        const auto first = t.ops.begin() + static_cast<std::ptrdiff_t>(start);
        const auto last = t.ops.begin() + static_cast<std::ptrdiff_t>(std::min(len, start + chunk));
        t.ops.erase(first, last);
        if (accept(t)) {
          n = std::max<std::size_t>(n - 1, 2);
          reduced = true;
        }
      }
      if (!reduced) {
        if (n >= len) break;
        n = std::min(len, n * 2);
      }
    }
    if (best_.ops.size() == 1) {
      Trace<H> t = best_;
      t.ops.clear();
      static_cast<void>(accept(t));
    }
  }

  template <class T, class Rebuild>
  void shrink_structure(T value, Rebuild rebuild) {
    for (bool improved = true; improved;) {
      improved = false;
      for (auto&& c : Candidates<T>::of(value)) {
        if (Ranges<T>::ok(c) && rebuild(c)) {
          value = c;
          improved = true;
          break;
        }
      }
    }
  }

  void phase_structure() {
    shrink_structure(best_.config, [this](const typename H::Config& c) {
      Trace<H> t = best_;
      t.config = c;
      return accept(t);
    });
    for (std::size_t i = 0; i < best_.ops.size(); ++i) {
      shrink_structure(best_.ops[i], [this, i](const typename H::Op& op) {
        Trace<H> t = best_;
        t.ops[i] = op;
        return accept(t);
      });
    }
  }

  void phase_payloads() {
    for (std::size_t i = 0; i < best_.ops.size(); ++i) {
      shrink_bytes(best_.ops[i], [this, i](const typename H::Op& op) {
        Trace<H> t = best_;
        t.ops[i] = op;
        return accept(t);
      });
    }
  }

  Trace<H> best_;
  int code_;
  std::string scratch_;
  std::string cls_;
  std::string progress_;
  std::function<void(const Trace<H>&, const std::string&)> other_;
  std::function<bool(const Trace<H>&)> keeps_;
  std::size_t tried_ = 0;
};

class FailureIndex {
 public:
  explicit FailureIndex(std::filesystem::path dir) : dir_(std::move(dir)) {
    std::ifstream in(dir_ / "index.tsv");
    for (std::string line; std::getline(in, line);) {
      const std::size_t tab = line.find('\t');
      if (tab == std::string::npos) continue;
      const std::string id = line.substr(0, tab);
      classes_.try_emplace(line.substr(tab + 1, line.find('\t', tab + 1) - tab - 1), id);
      if (const auto bytes = read_file((dir_ / (id + ".trace.min")).string())) ids_.try_emplace(*bytes, id);
    }
    std::ifstream sides(dir_ / "side.tsv");
    for (std::string line; std::getline(sides, line);) sides_.insert(line.substr(std::min(line.find('\t'), line.size() - 1) + 1));
  }

  void record(const Bytes& minimal, const std::string& cls, const std::set<std::string>& actions) {
    const auto [at, fresh] = ids_.try_emplace(minimal, std::to_string(ids_.size() + 1));
    if (fresh) write_file((dir_ / (at->second + ".trace.min")).string(), minimal);
    classes_.try_emplace(cls, at->second);
    std::ofstream(dir_ / "index.tsv", std::ios::app) << at->second << '\t' << cls << '\t' << join({actions.begin(), actions.end()}) << '\n';
  }

  void record_side(const Bytes& trace, const std::string& cls) {
    if (classes_.contains(cls) || !sides_.insert(cls).second) return;
    const std::string name = "side-" + std::to_string(sides_.size()) + ".trace";
    write_file((dir_ / name).string(), trace);
    std::ofstream(dir_ / "side.tsv", std::ios::app) << name << '\t' << cls << '\n';
  }

  void record_known(const std::string& cls) {
    if (known_.insert(cls).second) std::ofstream(dir_ / "known.txt", std::ios::app) << cls << '\n';
  }

  [[nodiscard]] bool count_again(const std::string& cls) {
    const auto at = classes_.find(cls);
    if (at == classes_.end()) return false;
    std::ofstream(dir_ / "index.tsv", std::ios::app) << at->second << '\t' << cls << "\t\n";
    return true;
  }

  [[nodiscard]] std::string begin(const Bytes& original, const std::string& cls) const {
    std::ofstream(dir_ / "pending.class") << cls << '\n';
    write_file((dir_ / "pending.trace").string(), original);
    return (dir_ / "pending.trace").string();
  }

  void end() const {
    std::error_code ec;
    std::filesystem::remove(dir_ / "pending.trace", ec);
    std::filesystem::remove(dir_ / "pending.class", ec);
  }

  [[nodiscard]] std::size_t classes() const noexcept { return classes_.size(); }

 private:
  std::filesystem::path dir_;
  std::map<Bytes, std::string> ids_;
  std::map<std::string, std::string> classes_;
  std::set<std::string> sides_;
  std::set<std::string> known_;
};

template <class H, class Impl>
int shrink_and_report(const Bytes& original, const std::string& out_path, const std::string& sides = {}) {
  const auto trace = decode_trace<H>(original);
  if (!trace) {
    std::fprintf(stderr, "styx shrink: artifact is not a valid trace\n");
    return kUsage;
  }
  const std::string scratch = out_path + ".candidate";
  write_file(scratch, original);
  const int code = replay_out_of_process(scratch);
  if (code == kPass) {
    std::fprintf(stderr, "styx shrink: failure did not reproduce out of process\n");
    std::remove(scratch.c_str());
    return kMismatch;
  }
  std::size_t divergence = trace->ops.size();
  std::string cls;
  if (is_in_process_shrinkable(code)) {
    Verdict v = judge<H, Impl>(*trace);
    divergence = v.step;
    cls = std::move(v.cls);
  }
  Shrinker<H, Impl> shrinker(*trace, code, scratch, cls);
  std::optional<FailureIndex> index;
  if (!sides.empty()) {
    index.emplace(sides);
    shrinker.on_other_failure([&](const Trace<H>& t, const std::string& other) { index->record_side(encode_trace(t), other); });
  }
  const Trace<H>& best = shrinker.run(divergence);
  const Bytes shrunk = encode_trace(best);
  write_file(out_path, shrunk);
  std::remove(scratch.c_str());
  std::printf("styx shrink: exit %d, %zu ops -> shrunk to %zu op(s) after %zu candidates\n", code,
              trace->ops.size(), best.ops.size(), shrinker.candidates());
  std::printf("styx shrink: minimal trace %s written to %s\n", hex(shrunk).c_str(), out_path.c_str());
  if (!cls.empty()) std::printf("styx shrink: failure class %s\n", cls.c_str());
  return code;
}

template <class H, class Impl, class Sink>
void note_undocumented(std::optional<FailureIndex>& gaps, const Trace<H>& trace, const Verdict& v, Sink failed) {
  if (!v.undocumented || !gaps || gaps->count_again(v.cls)) return;
  std::set<std::string> seen;
  Shrinker<H, Impl> shrinker(trace, [&](const Trace<H>& t) {
    const Verdict got = judge<H, Impl>(t);
    if (got.code != kPass && (seen.insert(got.cls).second || !g_known_ops.empty())) failed(t, got);
    return got.undocumented && got.cls == v.cls;
  });
  gaps->record(encode_trace(shrinker.run(v.step)), v.cls, {});
}

template <class T>
[[nodiscard]] std::optional<T> take_last(std::vector<T>& items) {
  if (items.empty()) return std::nullopt;
  std::optional<T> item(std::move(items.back()));
  items.pop_back();
  return item;
}

template <class H, class Impl>
int collect(std::uint64_t seed, std::uint64_t runs, std::uint64_t max_ops, const std::string& dir, std::uint64_t limit,
            std::optional<FailureIndex>& gaps) {
  install_alloc_hook_once();
  load_known_failures<H>();
  FailureIndex index(dir);
  SplitMix64 rng(seed);
  std::uint64_t failing = 0;
  std::uint64_t known = 0;
  std::uint64_t run = 0;
  int first = kPass;
  KnownClasses skipped;
  skipped.list_in(index);
  Progress progress(runs);
  std::vector<std::pair<Trace<H>, Verdict>> met_while_shrinking;
  while ((run < runs || !met_while_shrinking.empty()) && index.classes() < limit) {
    progress.at(run, failing);
    const auto met = take_last(met_while_shrinking);
    if (!met) ++run;
    const Trace<H> trace = met ? met->first : arbitrary_trace<H>(rng, static_cast<std::size_t>(max_ops));
    const Verdict v = met ? met->second : judge<H, Impl>(trace);
    if (met) g_current = encode_trace(trace);
    note_undocumented<H, Impl>(gaps, trace, v, [&](const Trace<H>& t, const Verdict& failure) {
      index.record_side(encode_trace(t), failure.cls);
      met_while_shrinking.emplace_back(t, failure);
    });
    progress.count(v);
    if (v.code == kPass || skipped.skip(v)) continue;
    if (!is_in_process_shrinkable(v.code)) {
      write_file(g_artifact, g_current);
      return v.code;
    }
    Shrinker<H, Impl> shrinker(trace, v.code, {}, v.cls);
    shrinker.save_progress_to(index.begin(encode_trace(trace), v.cls));
    shrinker.on_other_failure([&](const Trace<H>& t, const std::string& cls) { index.record_side(encode_trace(t), cls); });
    const Trace<H>& best = shrinker.run(v.step);
    const Bytes minimal = encode_trace(best);
    if (std::find(g_known_ops.begin(), g_known_ops.end(), minimal) != g_known_ops.end()) {
      if (!met) ++known;
      index.record_known(v.cls);
      index.end();
      continue;
    }
    ++failing;
    if (first == kPass) first = v.code;
    std::set<std::string> actions;
    for (const auto& op : best.ops) actions.insert(Label<typename H::Op>::of(op));
    index.record(minimal, v.cls, actions);
    index.end();
  }
  std::printf("styx check: %llu traces, %llu failures (seed %llu)\n", static_cast<unsigned long long>(run),
              static_cast<unsigned long long>(failing), static_cast<unsigned long long>(seed));
  if (known > 0) std::printf("styx check: %llu traces hit known failures\n", static_cast<unsigned long long>(known));
  progress.report();
  return first;
}

[[nodiscard]] inline std::optional<std::uint64_t> parse_u64(std::string_view sv) {
  const std::string s(sv);
  std::uint64_t v = 0;
  const auto* end = s.data() + s.size();
  const auto [ptr, ec] = std::from_chars(s.data(), end, v);
  if (ec != std::errc{} || ptr != end) return std::nullopt;
  return v;
}

template <class H, class Impl>
int replay(const std::string& path) {
  const auto bytes = read_file(path);
  if (!bytes) return kUsage;
  const auto trace = decode_trace<H>(*bytes);
  if (!trace) return kUsage;
  const Verdict v = judge<H, Impl>(*trace);
  if (v.code != kPass) std::printf("styx replay: %s at step %zu\n", verdict_name(v.code), v.step);
  return v.code;
}

template <class H, class Impl>
int write_transcript(const std::string& trace_path, const std::string& out_path) {
  const auto bytes = read_file(trace_path);
  if (!bytes) return kUsage;
  const auto trace = decode_trace<H>(*bytes);
  if (!trace) return kUsage;
  Bytes out;
  write_file(out_path, out);
  static_cast<void>(run_impl<H, Impl>(*trace, [&](const Bytes& seg) {
    out.insert(out.end(), seg.begin(), seg.end());
    write_file(out_path, out);
  }));
  return kPass;
}

struct DiffKey {
  std::uint64_t full = 1469598103934665603ULL;
  std::uint64_t shape = 1469598103934665603ULL;
};

inline void fnv_mix(std::uint64_t& h, const Bytes& bytes) {
  for (const std::uint8_t b : bytes) {
    h ^= b;
    h *= 1099511628211ULL;
  }
  h ^= 0xffULL;
  h *= 1099511628211ULL;
}

class ShapeEncoding {
 public:
  ShapeEncoding() { g_shape_encoding = true; }
  ~ShapeEncoding() { g_shape_encoding = false; }
  ShapeEncoding(const ShapeEncoding&) = delete;
  ShapeEncoding& operator=(const ShapeEncoding&) = delete;
};

template <class T>
[[nodiscard]] bool append_shape(ByteCursor& in, Bytes& out) {
  const auto value = Codec<T>::decode(in);
  if (!value) return false;
  const ShapeEncoding shape;
  append(out, *value);
  return true;
}

template <class H>
[[nodiscard]] Bytes shape_of_head(const Bytes& seg) {
  if (seg.empty()) return seg;
  ByteCursor in(std::span<const std::uint8_t>(seg).subspan(1));
  Bytes out{seg[0]};
  const bool ok = seg[0] == 0 ? append_shape<typename H::Observable>(in, out)
                              : append_shape<typename H::InitError>(in, out);
  return ok && in.at_end() ? out : seg;
}

template <class H>
[[nodiscard]] Bytes shape_of_step(const Bytes& seg) {
  ByteCursor in(seg);
  Bytes out;
  const bool ok = append_shape<typename H::Response>(in, out) && append_shape<typename H::Observable>(in, out);
  return ok && in.at_end() ? out : seg;
}

template <class H, class Impl, class OnStep>
[[nodiscard]] std::vector<DiffKey> diff_steps(const Trace<H>& trace, OnStep on_step) {
  std::vector<DiffKey> steps;
  bool head = true;
  const ImplRun r = run_impl_checked<H, Impl>(trace, [&](const Bytes& seg) {
    DiffKey k;
    fnv_mix(k.full, seg);
    fnv_mix(k.shape, head ? shape_of_head<H>(seg) : shape_of_step<H>(seg));
    steps.push_back(k);
    head = false;
    on_step(steps);
  });
  if (r.fault != 0) {
    const std::uint64_t fault = static_cast<std::uint64_t>(static_cast<unsigned>(r.fault)) * 2654435761ULL;
    steps.push_back(DiffKey{fault, fault});
  }
  return steps;
}

[[nodiscard]] inline Bytes steps_record(const std::vector<DiffKey>& steps, int verdict) {
  Bytes buf{static_cast<std::uint8_t>(verdict)};
  const auto n = static_cast<std::uint32_t>(steps.size());
  for (unsigned b = 0; b < 4U; ++b) buf.push_back(static_cast<std::uint8_t>(n >> (b * 8U)));
  for (const DiffKey& k : steps) {
    for (unsigned b = 0; b < 8U; ++b) buf.push_back(static_cast<std::uint8_t>(k.full >> (b * 8U)));
    for (unsigned b = 0; b < 8U; ++b) buf.push_back(static_cast<std::uint8_t>(k.shape >> (b * 8U)));
  }
  return buf;
}

struct Recorded {
  int verdict = kPass;
  std::vector<DiffKey> steps;
};

[[nodiscard]] inline std::optional<Recorded> read_steps(const std::string& path) {
  const auto bytes = read_file(path);
  if (!bytes || bytes->size() < 5) return std::nullopt;
  const auto at = [&](std::size_t pos, std::size_t width) {
    std::uint64_t v = 0;
    for (std::size_t b = width; b-- > 0;) v = (v << 8U) | (*bytes)[pos + b];
    return v;
  };
  const std::uint64_t n = at(1, 4);
  if (bytes->size() != 5 + n * 16) return std::nullopt;
  Recorded r;
  r.verdict = (*bytes)[0];
  for (std::size_t i = 0; i < n; ++i) r.steps.push_back(DiffKey{at(5 + i * 16, 8), at(13 + i * 16, 8)});
  return r;
}

struct DiffClass {
  std::uint64_t a = 0;
  std::uint64_t b = 0;
  friend bool operator==(const DiffClass&, const DiffClass&) = default;
};

[[nodiscard]] inline std::optional<DiffClass> diff_class(const std::vector<DiffKey>& a, const std::vector<DiffKey>& b) {
  const std::size_t n = std::max(a.size(), b.size());
  for (std::size_t i = 0; i < n; ++i) {
    const bool has_a = i < a.size();
    const bool has_b = i < b.size();
    if (has_a && has_b && a[i].full == b[i].full) continue;
    return DiffClass{has_a ? a[i].shape : ~std::uint64_t{0}, has_b ? b[i].shape : ~std::uint64_t{1}};
  }
  return std::nullopt;
}

template <class H, class Impl>
int diff_record(std::uint64_t seed, std::uint64_t runs, std::uint64_t max_ops, bool with_verdict, const std::string& out) {
  install_alloc_hook_once();
  SplitMix64 rng(seed);
  std::ofstream f(out, std::ios::binary | std::ios::trunc);
  if (!f) return kUsage;
  for (std::uint64_t i = 0; i < runs; ++i) {
    const Trace<H> trace = arbitrary_trace<H>(rng, static_cast<std::size_t>(max_ops));
    const std::vector<DiffKey> steps = diff_steps<H, Impl>(trace, [](const std::vector<DiffKey>&) {});
    const Bytes rec = steps_record(steps, with_verdict ? judge<H, Impl>(trace).code : kPass);
    f.write(reinterpret_cast<const char*>(rec.data()), static_cast<std::streamsize>(rec.size()));
    f.flush();
  }
  return kPass;
}

template <class H, class Impl>
int diff_key_file(const std::string& trace_path, const std::string& out) {
  install_alloc_hook_once();
  const auto bytes = read_file(trace_path);
  if (!bytes) return kUsage;
  const auto trace = decode_trace<H>(*bytes);
  if (!trace) return kUsage;
  write_file(out, steps_record({}, kPass));
  const std::vector<DiffKey> steps =
      diff_steps<H, Impl>(*trace, [&](const std::vector<DiffKey>& so_far) { write_file(out, steps_record(so_far, kPass)); });
  write_file(out, steps_record(steps, judge<H, Impl>(*trace).code));
  return kPass;
}

[[nodiscard]] inline std::optional<Recorded> spawn_steps(const std::string& prog_path, const std::string& trace_path,
                                                         const std::string& out) {
  std::remove(out.c_str());
  posix_spawn_file_actions_t actions{};
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
  std::string prog = prog_path;
  std::string flag = "--diff-key";
  std::string arg = trace_path;
  std::string dst = out;
  std::vector<char*> argv{prog.data(), flag.data(), arg.data(), dst.data(), nullptr};
  pid_t pid = 0;
  const int rc = posix_spawn(&pid, prog.c_str(), &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) return std::nullopt;
  int status = 0;
  if (waitpid(pid, &status, 0) != pid) return std::nullopt;
  auto rec = read_steps(out);
  std::remove(out.c_str());
  if (!rec) return std::nullopt;
  const bool clean = WIFEXITED(status) && WEXITSTATUS(status) == kPass;
  if (!clean) {
    const int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    const std::uint64_t mark = 0xc0ffee00ULL + static_cast<std::uint64_t>(code);
    rec->steps.push_back(DiffKey{mark, mark});
    rec->verdict = code;
  }
  return rec;
}

template <class H, class Impl>
int diff_shrink(const std::string& trace_path, const std::string& other, const std::string& out) {
  const auto bytes = read_file(trace_path);
  if (!bytes) return kUsage;
  const auto trace = decode_trace<H>(*bytes);
  if (!trace) return kUsage;
  const std::string self = self_executable_path();
  const std::string scratch = out + ".candidate";
  const auto both = [&](const Trace<H>& t) -> std::optional<std::pair<Recorded, Recorded>> {
    write_file(scratch, encode_trace(t));
    auto a = spawn_steps(self, scratch, scratch + ".a");
    auto b = spawn_steps(other, scratch, scratch + ".b");
    if (!a || !b) return std::nullopt;
    return std::pair{std::move(*a), std::move(*b)};
  };
  const auto r0 = both(*trace);
  const auto cls = r0 ? diff_class(r0->first.steps, r0->second.steps) : std::nullopt;
  if (!cls) {
    std::fprintf(stderr, "styx diff shrink: no divergence to shrink on this trace\n");
    std::remove(scratch.c_str());
    return kUsage;
  }
  Shrinker<H, Impl> shrinker(*trace, [&](const Trace<H>& t) {
    const auto r = both(t);
    return r && r->first.verdict == r0->first.verdict && r->second.verdict == r0->second.verdict &&
           diff_class(r->first.steps, r->second.steps) == cls;
  });
  const Trace<H>& best = shrinker.run(trace->ops.size());
  write_file(out, encode_trace(best));
  std::remove(scratch.c_str());
  std::printf("styx diff shrink: %zu ops -> shrunk to %zu op(s) after %zu candidates\n", trace->ops.size(),
              best.ops.size(), shrinker.candidates());
  return kPass;
}

template <class H>
int diff_dump(std::uint64_t seed, std::uint64_t index, std::uint64_t max_ops, const std::string& out) {
  SplitMix64 rng(seed);
  Trace<H> trace;
  for (std::uint64_t i = 0; i <= index; ++i) trace = arbitrary_trace<H>(rng, static_cast<std::size_t>(max_ops));
  write_file(out, encode_trace(trace));
  return kPass;
}

}

#include "styx_concurrent.hpp"

namespace styx::check {

template <class H, class Impl>
int main(int argc, char** argv) {
  g_artifact = "styx-failure.trace";
  std::vector<std::string_view> args(argv + 1, argv + argc);
  std::uint64_t seed = 0;
  std::uint64_t runs = 10000;
  std::uint64_t max_ops = 64;
  std::uint64_t threads = 1;
  std::uint64_t linearize_steps = 200000;
  std::uint64_t deadlock_timeout_ms = 500;
  bool deadlock_timeout_set = false;
  SchedPolicy sched_policy = SchedPolicy::Portfolio;
  bool sched_set = false;
  std::uint8_t pct_depth = 3U;
  bool pct_depth_set = false;
  bool hang_check_only = false;
  std::uint64_t retries = 1;
  std::optional<std::string> replay_path;
  std::optional<std::string> shrink_path;
  std::optional<std::string> transcript_path;
  std::optional<std::string> replay_history_path;
  std::optional<std::string> replay_workload_path;
  std::optional<std::string> shrink_workload_path;
  std::string history_out;
  std::string collect_dir;
  std::string sides_dir;
  std::string gaps_dir;
  std::uint64_t collect_limit = 0;
  int diff_mode = 0;
  std::uint64_t diff_p0 = 0;
  std::uint64_t diff_p1 = 0;
  std::string diff_file;
  std::string diff_trace;
  std::string diff_other;
  bool diff_judge = false;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string_view a = args[i];
    const bool has_value = i + 1 < args.size();
    if (a == "--diff-judge") {
      diff_judge = true;
      continue;
    }
    if (a == "--hang-check-only") {
      hang_check_only = true;
      continue;
    }
    if ((a == "--diff-key" || a == "--diff-shrink") && i + 2 < args.size()) {
      diff_mode = a == "--diff-key" ? 3 : 4;
      diff_trace = std::string(args[i + 1]);
      diff_file = std::string(args[i + 2]);
      if (diff_mode == 4) {
        if (i + 3 >= args.size()) return kUsage;
        diff_other = diff_file;
        diff_file = std::string(args[i + 3]);
        ++i;
      }
      i += 2;
      continue;
    }
    if (a == "--collect" && i + 2 < args.size()) {
      const auto limit = parse_u64(args[i + 2]);
      if (!limit) return kUsage;
      collect_dir = std::string(args[i + 1]);
      collect_limit = *limit;
      i += 2;
      continue;
    }
    if ((a == "--diff-record" || a == "--diff-dump") && i + 3 < args.size()) {
      diff_mode = a == "--diff-record" ? 1 : 2;
      const auto p0 = parse_u64(args[i + 1]);
      const auto p1 = parse_u64(args[i + 2]);
      diff_file = std::string(args[i + 3]);
      if (!p0 || !p1) return kUsage;
      diff_p0 = *p0;
      diff_p1 = *p1;
      i += 3;
      continue;
    }
    if (a == "--sides" && has_value) {
      sides_dir = std::string(args[++i]);
    } else if (a == "--replay-trace" && has_value) {
      replay_path = std::string(args[++i]);
    } else if (a == "--impl-transcript" && has_value) {
      transcript_path = std::string(args[++i]);
    } else if (a == "--shrink" && has_value) {
      shrink_path = std::string(args[++i]);
    } else if (a == "--replay-history" && has_value) {
      replay_history_path = std::string(args[++i]);
    } else if (a == "--replay-workload" && has_value) {
      replay_workload_path = std::string(args[++i]);
    } else if (a == "--shrink-workload" && has_value) {
      shrink_workload_path = std::string(args[++i]);
    } else if (a == "--history-out" && has_value) {
      history_out = std::string(args[++i]);
    } else if (a == "--sched" && has_value) {
      const std::string_view sv = args[++i];
      if (sv == "portfolio") {
        sched_policy = SchedPolicy::Portfolio;
      } else if (sv == "pct") {
        sched_policy = SchedPolicy::Pct;
      } else if (sv == "contention") {
        sched_policy = SchedPolicy::Contention;
      } else {
        return kUsage;
      }
      sched_set = true;
    } else if (a == "--pct-depth" && has_value) {
      const auto v = parse_u64(args[++i]);
      if (!v || *v > 16U) return kUsage;
      pct_depth = static_cast<std::uint8_t>(*v);
      pct_depth_set = true;
    } else if (a == "--undocumented" && has_value) {
      gaps_dir = std::string(args[++i]);
    } else if (a == "--artifact" && has_value) {
      g_artifact = std::string(args[++i]);
    } else if ((a == "--seed" || a == "--runs" || a == "--max-ops" || a == "--threads" || a == "--linearize-steps" ||
                a == "--retries" || a == "--deadlock-timeout") &&
               has_value) {
      const auto v = parse_u64(args[++i]);
      if (!v) return kUsage;
      if (a == "--seed") seed = *v;
      else if (a == "--runs") runs = *v;
      else if (a == "--max-ops") max_ops = *v;
      else if (a == "--threads") threads = *v;
      else if (a == "--linearize-steps") linearize_steps = *v;
      else if (a == "--deadlock-timeout") {
        if (*v < 1) return kUsage;
        deadlock_timeout_ms = *v;
        deadlock_timeout_set = true;
      } else retries = *v;
    } else {
      std::fprintf(stderr, "usage: [--seed N] [--runs N] [--max-ops N] [--threads N] [--linearize-steps N]\n"
                           "       [--deadlock-timeout MS] [--sched portfolio|pct|contention] [--pct-depth N]\n"
                           "       [--artifact FILE] [--history-out FILE]\n"
                           "       [--replay-trace FILE [--impl-transcript OUT]] [--shrink FILE]\n"
                           "       [--replay-history FILE] [--replay-workload FILE [--retries N]]\n"
                           "       [--shrink-workload FILE]\n");
      return kUsage;
    }
  }
#if defined(STYX_SANITIZED)
  __sanitizer_set_death_callback(on_sanitizer_death);
#endif
  install_crash_handlers();
  if (diff_mode != 0) g_artifact.clear();
  if (diff_mode == 1) return diff_record<H, Impl>(diff_p0, diff_p1, max_ops, diff_judge, diff_file);
  if (diff_mode == 3) return diff_key_file<H, Impl>(diff_trace, diff_file);
  if (diff_mode == 4) return diff_shrink<H, Impl>(diff_trace, diff_other, diff_file);
  if (diff_mode == 2) return diff_dump<H>(diff_p0, diff_p1, max_ops, diff_file);
  if (threads == 0 || threads > 64 || deadlock_timeout_ms == 0) return kUsage;
  if (replay_history_path) {
    g_artifact.clear();
    return replay_history_file<H, Impl>(*replay_history_path, linearize_steps);
  }
  if (replay_workload_path) {
    if (sched_set || pct_depth_set) {
      std::fprintf(stderr, "styx: --sched/--pct-depth cannot be combined with --replay-workload\n");
      return kUsage;
    }
    g_artifact.clear();
    return replay_workload_file<H, Impl>(*replay_workload_path, static_cast<std::size_t>(threads),
                                         static_cast<std::size_t>(retries), linearize_steps, deadlock_timeout_ms,
                                         history_out, hang_check_only);
  }
  if (shrink_workload_path) {
    g_artifact.clear();
    return shrink_workload_and_report<H, Impl>(*shrink_workload_path, history_out, static_cast<std::size_t>(threads),
                                               linearize_steps, deadlock_timeout_ms, sched_policy, pct_depth);
  }
  if (threads > 1) {
    if (replay_path || shrink_path || transcript_path) return kUsage;
    if (H::spec_can_be_silent) {
      std::fprintf(stderr, "styx: SpecSilent is ignored with --threads > 1; the spec's guesses are checked as rules\n");
    }
    const std::string work_path = g_artifact;
    g_artifact.clear();
    return run_concurrent_check<H, Impl>(seed, runs, max_ops, static_cast<std::size_t>(threads), linearize_steps,
                                         deadlock_timeout_ms, sched_policy, pct_depth, work_path, history_out);
  }
  if (deadlock_timeout_set) {
    std::fprintf(stderr, "styx: --deadlock-timeout requires --threads > 1\n");
    return kUsage;
  }
  if (sched_set || pct_depth_set) {
    std::fprintf(stderr, "styx: %s requires --threads > 1\n", sched_set ? "--sched" : "--pct-depth");
    return kUsage;
  }
  if (replay_path) g_artifact.clear();
  if (replay_path && transcript_path) return write_transcript<H, Impl>(*replay_path, *transcript_path);
  if (replay_path) return replay<H, Impl>(*replay_path);
  if (shrink_path) {
    const auto bytes = read_file(*shrink_path);
    if (!bytes) return kUsage;
    return shrink_and_report<H, Impl>(*bytes, *shrink_path + ".min", sides_dir);
  }
  std::optional<FailureIndex> gaps;
  if (kSilentApplies<H> && !gaps_dir.empty()) gaps.emplace(gaps_dir);
  if (!collect_dir.empty()) {
    return collect<H, Impl>(seed, runs, max_ops, collect_dir, collect_limit, gaps);
  }
  install_alloc_hook_once();
  load_known_failures<H>();
  SplitMix64 rng(seed);
  std::uint64_t known = 0;
  KnownClasses skipped;
  Progress progress(runs);
  std::uint64_t run = 0;
  std::vector<std::pair<Trace<H>, Verdict>> met_while_shrinking;
  while (run < runs || !met_while_shrinking.empty()) {
    progress.at(run, 0);
    const auto met = take_last(met_while_shrinking);
    if (!met) ++run;
    const Trace<H> trace = met ? met->first : arbitrary_trace<H>(rng, static_cast<std::size_t>(max_ops));
    const Verdict v = met ? met->second : judge<H, Impl>(trace);
    if (met) g_current = encode_trace(trace);
    note_undocumented<H, Impl>(gaps, trace, v, [&](const Trace<H>& t, const Verdict& failure) {
      met_while_shrinking.emplace_back(t, failure);
    });
    progress.count(v);
    if (v.code == kPass || skipped.skip(v)) continue;
    if (!g_known_ops.empty() && is_in_process_shrinkable(v.code)) {
      const Bytes original = encode_trace(trace);
      Shrinker<H, Impl> quick(trace, v.code, g_artifact + ".candidate", v.cls);
      const Bytes canonical = encode_trace(quick.run(v.step));
      g_current = original;
      if (std::find(g_known_ops.begin(), g_known_ops.end(), canonical) != g_known_ops.end()) {
        if (!met) ++known;
        continue;
      }
    }
    write_file(g_artifact, g_current);
    std::printf("styx check: %s at run %llu, step %zu (seed %llu); trace written to %s\n", verdict_name(v.code),
                static_cast<unsigned long long>(run - 1), v.step, static_cast<unsigned long long>(seed),
                g_artifact.c_str());
    if (!is_in_process_shrinkable(v.code)) return v.code;
    return shrink_and_report<H, Impl>(g_current, g_artifact + ".min");
  }
  std::printf("styx check: %llu traces, %s matches the Lean oracle\n", static_cast<unsigned long long>(runs),
              std::string(H::name).c_str());
  if (known > 0) std::printf("styx check: %llu traces hit known failures\n", static_cast<unsigned long long>(known));
  progress.report();
  return kPass;
}

#if defined(STYX_LIBFUZZER)
template <class H, class Impl>
int fuzz_one(const std::uint8_t* data, std::size_t size, std::size_t max_ops) {
  install_alloc_hook_once();
  ByteRng rng(std::span<const std::uint8_t>(data, size));
  Trace<H> trace{Codec<typename H::Config>::arbitrary(rng), {}};
  while (!rng.exhausted() && trace.ops.size() < max_ops) trace.ops.push_back(Codec<typename H::Op>::arbitrary(rng));
  if (const char* convert = std::getenv("STYX_CONVERT_TO")) {
    write_file(convert, encode_trace(trace));
    return 0;
  }
  const Verdict v = judge<H, Impl>(trace);
  if (v.code != kPass) {
    std::fprintf(stderr, "styx fuzz: %s at step %zu\n", verdict_name(v.code), v.step);
    std::abort();
  }
  return 0;
}
#endif

}
