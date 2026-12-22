#ifndef STYX_FFI_BRIDGE_H
#define STYX_FFI_BRIDGE_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#  define STYX_API __declspec(dllimport)
#else
#  define STYX_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif
typedef int32_t styx_status;
#define STYX_INIT_REJECTED ((styx_status)1)
#define STYX_OK ((styx_status)0)
#define STYX_ERR_HANDLE ((styx_status)-1)
#define STYX_ERR_DECODE ((styx_status)-2)
#define STYX_ERR_BUF_TOO_SMALL ((styx_status)-3)
#define STYX_ERR_INTERNAL ((styx_status)-4)

STYX_API void styx_oracle_runtime_init(void);
STYX_API styx_status styx_oracle_init(const uint8_t *cfg, size_t len, uint64_t *out_handle);
STYX_API styx_status styx_oracle_step(uint64_t handle, const uint8_t *op, size_t len, uint8_t *out,
                                  size_t *out_len);
STYX_API styx_status styx_oracle_observe(uint64_t handle, uint8_t *out, size_t *out_len);
STYX_API styx_status styx_oracle_silent(uint64_t handle, const uint8_t *op, size_t len, int32_t *out);
STYX_API styx_status styx_oracle_input(const uint8_t *op, size_t len, uint8_t *out, size_t *out_len);
STYX_API styx_status styx_oracle_linearize(const uint8_t *hist, size_t len, uint64_t max_steps,
                                           uint8_t *out, size_t *out_len);
STYX_API void styx_oracle_free(uint64_t handle);
STYX_API uint64_t styx_lcg_next(uint64_t state);
STYX_API uint64_t styx_lcg_iter(uint64_t steps, uint64_t state);

#ifdef __cplusplus
}
#endif

#endif
