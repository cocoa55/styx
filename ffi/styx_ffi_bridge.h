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
STYX_API void styx_oracle_runtime_init(void);
STYX_API uint64_t styx_lcg_next(uint64_t state);
STYX_API uint64_t styx_lcg_iter(uint64_t steps, uint64_t state);

#ifdef __cplusplus
}
#endif

#endif
