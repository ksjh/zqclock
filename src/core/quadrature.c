#include "quadrature.h"

// Index: (previous << 2) | current. Gray sequence 00 -> 01 -> 11 -> 10 -> 00 is
// +1.
static const int8_t transition[16] = {
    0,  +1, -1, 0,  //
    -1, 0,  0,  +1, //
    +1, 0,  0,  -1, //
    0,  -1, +1, 0,
};

void quad_init(quad_t *q, uint8_t ab_at_rest) {
  q->state = ab_at_rest & 3u;
  q->rest = q->state;
  q->acc = 0;
}

int quad_update(quad_t *q, uint8_t ab) {
  ab &= 3u;
  if (ab == q->state) {
    return 0;
  }
  q->acc = (int8_t)(q->acc + transition[(q->state << 2) | ab]);
  q->state = ab;
  if (ab != q->rest) {
    return 0;
  }
  const int8_t acc = q->acc;
  q->acc = 0;
  if (acc >= 2)
    return 1;
  if (acc <= -2)
    return -1;
  return 0; // bounced back to the same detent
}
