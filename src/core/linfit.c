#include "linfit.h"

void linfit_reset(linfit_t *f) {
  f->n = 0;
  f->x0 = 0;
  f->st = 0;
  f->stt = 0;
  f->sx = 0;
  f->stx = 0;
}

void linfit_add(linfit_t *f, int32_t t, int64_t phase_ps) {
  if (f->n == 0) {
    f->x0 = phase_ps;
  }
  const int64_t x = phase_ps - f->x0;
  f->n++;
  f->st += t;
  f->stt += (int64_t)t * t;
  f->sx += x;
  f->stx += t * x;
}

// Division rounded to nearest, den > 0
static int64_t div_round(int64_t num, int64_t den) {
  return (num >= 0) ? (num + den / 2) / den : -((-num + den / 2) / den);
}

bool linfit_slope(const linfit_t *f, int32_t *slope_ppt) {
  // slope = (n*Stx - St*Sx) / (n*Stt - St^2); the denominator is n^2 times
  // the variance of t, so it is zero exactly when all t are equal.
  const int64_t den = (int64_t)f->n * f->stt - f->st * f->st;
  if (f->n < 2 || den <= 0) {
    return false;
  }
  const int64_t num = (int64_t)f->n * f->stx - f->st * f->sx;
  const int64_t slope = div_round(num, den);
  if (slope > INT32_MAX || slope < INT32_MIN) {
    return false;
  }
  *slope_ppt = (int32_t)slope;
  return true;
}
