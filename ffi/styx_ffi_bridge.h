/* C ABI between C++23 and the Lean-compiled oracle. No Lean types cross it. */
#ifndef STYX_FFI_BRIDGE_H
#define STYX_FFI_BRIDGE_H

#include <stdint.h>

#if defined(_WIN32)
#  define STYX_API __declspec(dllimport)
#else
#  define STYX_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Idempotent; aborts the process if the Lean runtime cannot initialize. */
STYX_API void styx_oracle_runtime_init(void);

/* M0 LCG oracle (Knuth MMIX constants, mod 2^64). Require prior runtime init. */
STYX_API uint64_t styx_lcg_next(uint64_t state);
STYX_API uint64_t styx_lcg_iter(uint64_t steps, uint64_t state);

#ifdef __cplusplus
}
#endif

#endif /* STYX_FFI_BRIDGE_H */
