#include <stdint.h>

int tally_try_add(uint16_t limit, uint16_t *total, uint16_t n) {
  const uint32_t next = (uint32_t)*total + n;
  if (next > limit) return 1;
  *total = (uint16_t)next;
  return 0;
}
