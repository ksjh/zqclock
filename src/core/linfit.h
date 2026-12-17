/*
 * Least-squares straight line through phase samples, in integer arithmetic.
 *
 * Phase is the time error of the local clock against GPS in picoseconds, so
 * the slope in ps/s is directly the fractional frequency offset in 1e-12
 * (ppt). For white phase noise the slope's standard deviation is about
 * sqrt(12) * sigma_x / tau^1.5, compared with sqrt(2) * sigma_x / tau for the
 * difference of the end points (i.e. averaging the per-second counts).
 *
 * Samples are added with their time index, so missing seconds are simply
 * left out. Phases are stored relative to the first sample to keep the sums
 * small: with t < 2^15 s and |x - x0| < 2^40 ps (1.1 s) nothing overflows.
 */
#ifndef LINFIT_H
#define LINFIT_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  int32_t n;
  int64_t x0;  // phase of the first sample
  int64_t st;  // sum t
  int64_t stt; // sum t^2
  int64_t sx;  // sum (x - x0)
  int64_t stx; // sum t * (x - x0)
} linfit_t;

void linfit_reset(linfit_t *f);
void linfit_add(linfit_t *f, int32_t t, int64_t phase_ps);

// Slope in ps/s (= ppt), rounded to nearest. False with fewer than two
// distinct time indices or if the result does not fit into int32.
bool linfit_slope(const linfit_t *f, int32_t *slope_ppt);

#endif
