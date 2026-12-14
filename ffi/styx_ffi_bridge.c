#include "styx_ffi_bridge.h"

#include <lean/lean.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

extern void lean_initialize_runtime_module(void);
extern lean_object *runtime_initialize_styx_Styx(uint8_t builtin);
#ifdef STYX_EXTRA_INIT
extern lean_object *STYX_EXTRA_INIT(uint8_t builtin);
#endif
extern uint64_t styx_lean_lcg_next(uint64_t);
extern uint64_t styx_lean_lcg_iter(uint64_t, uint64_t);

static pthread_once_t g_init_once = PTHREAD_ONCE_INIT;
static int g_initialized = 0;

static void check_init(lean_object *res) {
  if (!lean_io_result_is_ok(res)) {
    lean_io_result_show_error(res);
    lean_dec_ref(res);
    fputs("styx: Lean module initialization failed\n", stderr);
    abort();
  }
  lean_dec_ref(res);
}

static void install_signal_stack(void) {
  static char stack[1U << 20U];
  stack_t ss = {0};
  ss.ss_sp = stack;
  ss.ss_size = sizeof stack;
  if (sigaltstack(&ss, NULL) != 0) abort();
}

static void runtime_init_once(void) {
  lean_initialize_runtime_module();
  install_signal_stack();
  check_init(runtime_initialize_styx_Styx(1));
#ifdef STYX_EXTRA_INIT
  check_init(STYX_EXTRA_INIT(1));
#endif
  lean_io_mark_end_initialization();
  g_initialized = 1;
}

void styx_oracle_runtime_init(void) {
  if (pthread_once(&g_init_once, runtime_init_once) != 0) abort();
}

void styx_bridge_require_init(void) {
  if (__builtin_expect(!g_initialized, 0)) {
    fputs("styx: oracle called before styx_oracle_runtime_init()\n", stderr);
    abort();
  }
}

uint64_t styx_lcg_next(uint64_t state) {
  styx_bridge_require_init();
  return styx_lean_lcg_next(state);
}

uint64_t styx_lcg_iter(uint64_t steps, uint64_t state) {
  styx_bridge_require_init();
  return styx_lean_lcg_iter(steps, state);
}
