#include "styx_ffi_bridge.h"

#include <lean/lean.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

/* Exported by libleanrt but not declared in lean.h (Lean-generated main() declares it too). */
extern void lean_initialize_runtime_module(void);

/* Emitted by Lake from Styx.lean / Styx/Lcg.lean. */
extern lean_object *initialize_styx_Styx(uint8_t builtin);
extern uint64_t styx_lean_lcg_next(uint64_t);
extern uint64_t styx_lean_lcg_iter(uint64_t, uint64_t);

static pthread_once_t g_init_once = PTHREAD_ONCE_INIT;
static int g_initialized = 0;

static void runtime_init_once(void) {
  lean_initialize_runtime_module();
  lean_object *res = initialize_styx_Styx(1);
  if (!lean_io_result_is_ok(res)) {
    lean_io_result_show_error(res);
    lean_dec_ref(res);
    fputs("styx: Lean module initialization failed\n", stderr);
    abort();
  }
  lean_dec_ref(res);
  lean_io_mark_end_initialization();
  g_initialized = 1;
}

void styx_oracle_runtime_init(void) {
  if (pthread_once(&g_init_once, runtime_init_once) != 0) abort();
}

static void require_init(void) {
  if (__builtin_expect(!g_initialized, 0)) {
    fputs("styx: oracle called before styx_oracle_runtime_init()\n", stderr);
    abort();
  }
}

uint64_t styx_lcg_next(uint64_t state) {
  require_init();
  return styx_lean_lcg_next(state);
}

uint64_t styx_lcg_iter(uint64_t steps, uint64_t state) {
  require_init();
  return styx_lean_lcg_iter(steps, state);
}
