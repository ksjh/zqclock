#include "core/linfit.h"
#include "test.h"

#include <math.h>
#include <stdint.h>

// Deterministic Gaussian noise (xorshift32 + Box-Muller)
static uint32_t rng = 12345;
static double uniform(void) {
  rng ^= rng << 13;
  rng ^= rng >> 17;
  rng ^= rng << 5;
  return (rng + 0.5) / 4294967296.0;
}
static double gauss(void) {
  return sqrt(-2.0 * log(uniform())) * cos(6.283185307179586 * uniform());
}

int main(void) {
  linfit_t f;
  int32_t s;

  // Too few points
  linfit_reset(&f);
  CHECK(!linfit_slope(&f, &s));
  linfit_add(&f, 0, 5);
  CHECK(!linfit_slope(&f, &s));
  // same t twice: no slope defined
  linfit_add(&f, 0, 7);
  CHECK(!linfit_slope(&f, &s));

  // Exact line, large absolute phase (offset removed internally), negative
  // slope
  linfit_reset(&f);
  for (int t = 0; t < 120; t++) {
    linfit_add(&f, t, 400000000000LL - 123456LL * t);
  }
  CHECK(linfit_slope(&f, &s));
  CHECK_EQ_INT(s, -123456);

  // Gaps are fine: only even seconds
  linfit_reset(&f);
  for (int t = 0; t < 60; t += 2) {
    linfit_add(&f, t, 1000LL * t + 77);
  }
  CHECK(linfit_slope(&f, &s));
  CHECK_EQ_INT(s, 1000);

  // Largest case the calibration produces: 100 ppm over 120 s
  linfit_reset(&f);
  for (int t = 0; t < 120; t++) {
    linfit_add(&f, t, 100000000LL * t);
  }
  CHECK(linfit_slope(&f, &s));
  CHECK_EQ_INT(s, 100000000);

  // Statistics: white phase noise sigma_x = 30 ns, tau = 20 s.
  // Theory: sqrt(12) * 30 ns / 20^1.5 = 1.162 ppb.
  const int runs = 4000;
  // ps
  const double sx = 30000.0;
  double sum = 0, sum2 = 0;
  for (int r = 0; r < runs; r++) {
    linfit_reset(&f);
    for (int t = 0; t < 20; t++) {
      linfit_add(&f, t, 5000LL * t + llround(sx * gauss()));
    }
    CHECK(linfit_slope(&f, &s));
    sum += s;
    sum2 += (double)s * s;
  }
  const double mean = sum / runs;
  const double sigma = sqrt(sum2 / runs - mean * mean);
  // Exact least-squares value for N = 20: sqrt(12 / (N (N^2 - 1))) * sigma_x
  const double expected = sqrt(12.0 / (20.0 * 399.0)) * sx;
  printf("slope mean %.1f ppt (true 5000), sigma %.1f ppt (theory %.1f)\n",
         mean, sigma, expected);
  CHECK(fabs(mean - 5000) < 4 * expected / sqrt(runs));
  CHECK(fabs(sigma / expected - 1) < 0.05);

  return TEST_RESULT();
}
