#pragma once

namespace styx::sched {

using PreemptHook = void (*)(void*) noexcept;

struct HookSlot {
  PreemptHook fn = nullptr;
  void* ctx = nullptr;
};

inline thread_local HookSlot g_hook{};

inline void preempt_point() noexcept {
  if (g_hook.fn != nullptr) {
    g_hook.fn(g_hook.ctx);
  }
}

class ScopedHook {
 public:
  ScopedHook(PreemptHook fn, void* ctx) noexcept : prev_(g_hook) {
    g_hook = HookSlot{fn, ctx};
  }

  ~ScopedHook() noexcept { g_hook = prev_; }

  ScopedHook(const ScopedHook&) = delete;
  ScopedHook& operator=(const ScopedHook&) = delete;

 private:
  HookSlot prev_;
};

}
