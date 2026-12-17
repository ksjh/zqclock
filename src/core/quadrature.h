/*
 * Rotary encoder decoding from sampled A/B levels (polled at 1 kHz).
 *
 * Each valid Gray-code transition counts +-1; invalid ones (both lines
 * changed, i.e. bounce or a missed sample) count 0. A detent is reported
 * when the encoder returns to its rest state with at least two quarter
 * steps in one direction, so bounce around the rest position cannot drift
 * the count away from the mechanical detents.
 */
#ifndef QUADRATURE_H
#define QUADRATURE_H

#include <stdint.h>

typedef struct {
  uint8_t state; // last A/B as (A << 1) | B
  uint8_t rest;  // A/B state at a detent
  int8_t acc;    // quarter steps since the last detent
} quad_t;

void quad_init(quad_t *q, uint8_t ab_at_rest);

// Feed one sample; returns +1, -1 or 0 detents
int quad_update(quad_t *q, uint8_t ab);

#endif
