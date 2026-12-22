#include "styx_ffi_bridge.h"

#include <lean/lean.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#ifndef STYX_ORACLE
#error "STYX_ORACLE must name the spec, e.g. -DSTYX_ORACLE=ring_buffer"
#endif

#define STYX_CAT3_(a, b, c) a##b##c
#define STYX_CAT3(a, b, c) STYX_CAT3_(a, b, c)
#define STYX_LEAN(fn) STYX_CAT3(styx_lean_, STYX_ORACLE, fn)

extern lean_object *STYX_LEAN(_init)(lean_object *cfg);
extern lean_object *STYX_LEAN(_step)(lean_object *state, lean_object *op);
extern lean_object *STYX_LEAN(_observe)(lean_object *state);
extern uint8_t STYX_LEAN(_silent)(lean_object *state, lean_object *op);
extern lean_object *STYX_LEAN(_input)(lean_object *op);
extern lean_object *STYX_LEAN(_linearize)(lean_object *hist, uint64_t max_steps);
extern void styx_bridge_require_init(void);

typedef struct {
  lean_object *state;
  lean_object *rejected;
  uint32_t generation;
  uint32_t next_free;
  int in_use;
} slot;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static slot *g_slots = NULL;
static uint32_t g_capacity = 0;
static uint32_t g_free_head = UINT32_MAX;

static uint64_t make_handle(uint32_t index, uint32_t generation) {
  return ((uint64_t)generation << 32) | ((uint64_t)index + 1U);
}

static slot *lookup(uint64_t handle) {
  const uint32_t low = (uint32_t)(handle & 0xffffffffU);
  if (low == 0U || low > g_capacity) return NULL;
  slot *s = &g_slots[low - 1U];
  if (!s->in_use || s->generation != (uint32_t)(handle >> 32)) return NULL;
  return s;
}

static int reserve_slot(uint32_t *out_index) {
  if (g_free_head == UINT32_MAX) {
    if (g_capacity >= (UINT32_MAX >> 1)) return 0;
    const uint32_t grown = g_capacity == 0U ? 16U : g_capacity * 2U;
    slot *next = realloc(g_slots, (size_t)grown * sizeof(slot));
    if (next == NULL) return 0;
    memset(next + g_capacity, 0, (size_t)(grown - g_capacity) * sizeof(slot));
    for (uint32_t i = grown; i-- > g_capacity;) {
      next[i].next_free = g_free_head;
      g_free_head = i;
    }
    g_slots = next;
    g_capacity = grown;
  }
  *out_index = g_free_head;
  g_free_head = g_slots[*out_index].next_free;
  return 1;
}

static lean_object *to_byte_array(const uint8_t *data, size_t len) {
  lean_object *arr = lean_alloc_sarray(1, len, len);
  if (len != 0U) memcpy(lean_sarray_cptr(arr), data, len);
  return arr;
}

static styx_status copy_out(lean_object *bytes, uint8_t *out, size_t *out_len) {
  const size_t size = lean_sarray_size(bytes);
  if (out_len == NULL || (out == NULL && *out_len != 0U)) return STYX_ERR_INTERNAL;
  if (size > *out_len) {
    *out_len = size;
    return STYX_ERR_BUF_TOO_SMALL;
  }
  if (size != 0U) memcpy(out, lean_sarray_cptr(bytes), size);
  *out_len = size;
  return STYX_OK;
}

styx_status styx_oracle_init(const uint8_t *cfg, size_t len, uint64_t *out_handle) {
  styx_bridge_require_init();
  if (out_handle == NULL || (cfg == NULL && len != 0U)) return STYX_ERR_INTERNAL;
  lean_object *res = STYX_LEAN(_init)(to_byte_array(cfg, len));
  if (lean_is_scalar(res)) return STYX_ERR_DECODE;
  lean_object *payload = lean_ctor_get(res, 0);
  lean_inc(payload);
  const int rejected = lean_obj_tag(res) == 1U;
  lean_dec(res);
  pthread_mutex_lock(&g_lock);
  uint32_t index = 0;
  if (!reserve_slot(&index)) {
    pthread_mutex_unlock(&g_lock);
    lean_dec(payload);
    return STYX_ERR_INTERNAL;
  }
  slot *s = &g_slots[index];
  s->in_use = 1;
  s->generation += 1U;
  s->state = rejected ? NULL : payload;
  s->rejected = rejected ? payload : NULL;
  *out_handle = make_handle(index, s->generation);
  pthread_mutex_unlock(&g_lock);
  return rejected ? STYX_INIT_REJECTED : STYX_OK;
}

styx_status styx_oracle_step(uint64_t handle, const uint8_t *op, size_t len, uint8_t *out,
                         size_t *out_len) {
  styx_bridge_require_init();
  if (op == NULL && len != 0U) return STYX_ERR_INTERNAL;
  pthread_mutex_lock(&g_lock);
  slot *s = lookup(handle);
  if (s == NULL || s->state == NULL) {
    pthread_mutex_unlock(&g_lock);
    return STYX_ERR_HANDLE;
  }
  lean_inc(s->state);
  lean_object *res = STYX_LEAN(_step)(s->state, to_byte_array(op, len));
  if (lean_is_scalar(res)) {
    pthread_mutex_unlock(&g_lock);
    return STYX_ERR_DECODE;
  }
  lean_object *pair = lean_ctor_get(res, 0);
  lean_object *next_state = lean_ctor_get(pair, 0);
  lean_object *bytes = lean_ctor_get(pair, 1);
  const styx_status status = copy_out(bytes, out, out_len);
  if (status == STYX_OK) {
    lean_inc(next_state);
    lean_dec(s->state);
    s->state = next_state;
  }
  pthread_mutex_unlock(&g_lock);
  lean_dec(res);
  return status;
}

styx_status styx_oracle_observe(uint64_t handle, uint8_t *out, size_t *out_len) {
  styx_bridge_require_init();
  pthread_mutex_lock(&g_lock);
  slot *s = lookup(handle);
  if (s == NULL) {
    pthread_mutex_unlock(&g_lock);
    return STYX_ERR_HANDLE;
  }
  styx_status status = STYX_OK;
  if (s->rejected != NULL) {
    status = copy_out(s->rejected, out, out_len);
  } else {
    lean_inc(s->state);
    lean_object *bytes = STYX_LEAN(_observe)(s->state);
    status = copy_out(bytes, out, out_len);
    lean_dec(bytes);
  }
  pthread_mutex_unlock(&g_lock);
  return status;
}

styx_status styx_oracle_silent(uint64_t handle, const uint8_t *op, size_t len, int32_t *out) {
  styx_bridge_require_init();
  if (out == NULL || (op == NULL && len != 0U)) return STYX_ERR_INTERNAL;
  pthread_mutex_lock(&g_lock);
  slot *s = lookup(handle);
  if (s == NULL || s->state == NULL) {
    pthread_mutex_unlock(&g_lock);
    return STYX_ERR_HANDLE;
  }
  lean_inc(s->state);
  *out = STYX_LEAN(_silent)(s->state, to_byte_array(op, len)) != 0U ? 1 : 0;
  pthread_mutex_unlock(&g_lock);
  return STYX_OK;
}

styx_status styx_oracle_input(const uint8_t *op, size_t len, uint8_t *out, size_t *out_len) {
  styx_bridge_require_init();
  if (op == NULL && len != 0U) return STYX_ERR_INTERNAL;
  pthread_mutex_lock(&g_lock);
  lean_object *res = STYX_LEAN(_input)(to_byte_array(op, len));
  styx_status status = STYX_ERR_DECODE;
  if (!lean_is_scalar(res)) status = copy_out(lean_ctor_get(res, 0), out, out_len);
  pthread_mutex_unlock(&g_lock);
  lean_dec(res);
  return status;
}

styx_status styx_oracle_linearize(const uint8_t *hist, size_t len, uint64_t max_steps, uint8_t *out,
                                  size_t *out_len) {
  styx_bridge_require_init();
  if (out_len == NULL || (out == NULL && *out_len != 0U) || (hist == NULL && len != 0U)) {
    return STYX_ERR_INTERNAL;
  }
  pthread_mutex_lock(&g_lock);
  lean_object *res = STYX_LEAN(_linearize)(to_byte_array(hist, len), max_steps);
  styx_status status = STYX_ERR_DECODE;
  if (!lean_is_scalar(res)) status = copy_out(lean_ctor_get(res, 0), out, out_len);
  lean_dec(res);
  pthread_mutex_unlock(&g_lock);
  return status;
}

void styx_oracle_free(uint64_t handle) {
  styx_bridge_require_init();
  pthread_mutex_lock(&g_lock);
  slot *s = lookup(handle);
  if (s != NULL) {
    if (s->state != NULL) lean_dec(s->state);
    if (s->rejected != NULL) lean_dec(s->rejected);
    s->state = NULL;
    s->rejected = NULL;
    s->in_use = 0;
    const uint32_t index = (uint32_t)(s - g_slots);
    s->next_free = g_free_head;
    g_free_head = index;
  }
  pthread_mutex_unlock(&g_lock);
}
