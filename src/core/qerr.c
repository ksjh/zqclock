#include "qerr.h"

#include <string.h>

void qerr_init(qerr_t *q) { memset(q, 0, sizeof(*q)); }

void qerr_on_tim_tp(qerr_t *q, uint32_t rx_ms, int32_t q_ps, bool valid) {
  // Replace a free slot, else the oldest one
  int slot = 0;
  for (int i = 0; i < QERR_SLOTS; i++) {
    if (!q->entry[i].used) {
      slot = i;
      break;
    }
    if ((int32_t)(q->entry[i].rx_ms - q->entry[slot].rx_ms) < 0) {
      slot = i;
    }
  }
  q->entry[slot] = (qerr_entry_t){true, valid, rx_ms, q_ps};
}

void qerr_gap(qerr_t *q) { q->history = 0; }

/*
 * Series in the window (d: phase change, e: qErr change, in QERR_UNIT_PS):
 *   0      d                     uncorrected
 *   1, 2   d_k   -/+ e_k         pairing as received
 *   3, 4   d_k   -/+ e_(k-1)     qErr applied one pulse late
 *   5, 6   d_(k-1) -/+ e_k       qErr applied one pulse early
 */
enum {
  RAW,
  P0_MINUS,
  P0_PLUS,
  LATE_MINUS,
  LATE_PLUS,
  EARLY_MINUS,
  EARLY_PLUS,
  SERIES
};
_Static_assert(SERIES == QERR_SERIES, "window series");

static void add(qerr_t *q, int i, int64_t v) {
  q->sum[i] += v;
  q->sumsq[i] += v * v;
}

static void reset_window(qerr_t *q) {
  memset(q->sum, 0, sizeof(q->sum));
  memset(q->sumsq, 0, sizeof(q->sumsq));
  q->n = 0;
}

// n^2 times the variance
static int64_t var_n2(const qerr_t *q, int i) {
  return (int64_t)q->n * q->sumsq[i] - q->sum[i] * q->sum[i];
}

static int64_t clamp64(int64_t v, int64_t lim) {
  return v > lim ? lim : (v < -lim ? -lim : v);
}

static int64_t min64(int64_t a, int64_t b) { return a < b ? a : b; }

static void evaluate_window(qerr_t *q) {
  const int64_t v_raw = var_n2(q, RAW);
  const int64_t v_minus = var_n2(q, P0_MINUS);
  const int64_t v_plus = var_n2(q, P0_PLUS);
  const int64_t v_shifted =
      min64(min64(var_n2(q, LATE_MINUS), var_n2(q, LATE_PLUS)),
            min64(var_n2(q, EARLY_MINUS), var_n2(q, EARLY_PLUS)));
  const int64_t m = QERR_PAIRING_MARGIN_PCT;

  // Best unshifted candidate
  const int best_sign = v_minus <= v_plus ? 1 : -1;
  const int64_t v_best = best_sign > 0 ? v_minus : v_plus;
  const int64_t v_other = best_sign > 0 ? v_plus : v_minus;

  q->pairing_suspect = 100 * v_shifted < m * v_best;
  if (q->pairing_suspect) {
    q->pairing_alarms++;
  }

  if (q->sign == 0) {
    if (2 * v_best < v_other && v_best < v_raw &&
        100 * v_best < m * v_shifted) {
      q->sign = (int8_t)best_sign;
    }
  } else {
    const int64_t v_corr = q->sign > 0 ? v_minus : v_plus;
    if (10 * v_corr > 11 * v_raw || q->pairing_suspect) {
      // correction no longer helps, or pairing doubtful
      q->sign = 0;
    }
  }
  reset_window(q);
}

int64_t qerr_apply(qerr_t *q, uint32_t capture_ms, int64_t phase_ps) {
  // Newest entry received before the capture; drop all of those
  int best = -1;
  for (int i = 0; i < QERR_SLOTS; i++) {
    if (!q->entry[i].used)
      continue;
    const int32_t age = (int32_t)(capture_ms - q->entry[i].rx_ms);
    // for a later pulse
    if (age <= 0)
      continue;
    if ((uint32_t)age <= QERR_MAX_AGE_MS &&
        (best < 0 || (int32_t)(q->entry[i].rx_ms - q->entry[best].rx_ms) > 0)) {
      best = i;
    }
    q->entry[i].used = false;
  }
  if (best < 0 || !q->entry[best].valid) {
    q->history = 0;
    return phase_ps;
  }
  const int32_t qps = q->entry[best].q_ps;
  q->matched++;
  q->last_q_ps = qps;

  // Statistics on second-to-second changes, in QERR_UNIT_PS; the clamp
  // keeps n * sum of squares far from int64 overflow
  const int64_t x_u = phase_ps / QERR_UNIT_PS;
  const int64_t q_u = qps / QERR_UNIT_PS;
  if (q->history >= 1) {
    const int64_t d = clamp64(x_u - q->prev_x, QERR_CLAMP);
    const int64_t e = clamp64(q_u - q->prev_q, QERR_CLAMP);
    if (q->history >= 2) {
      add(q, RAW, d);
      add(q, P0_MINUS, d - e);
      add(q, P0_PLUS, d + e);
      add(q, LATE_MINUS, d - q->prev_e);
      add(q, LATE_PLUS, d + q->prev_e);
      add(q, EARLY_MINUS, q->prev_d - e);
      add(q, EARLY_PLUS, q->prev_d + e);
      if (++q->n >= QERR_WINDOW) {
        evaluate_window(q);
      }
    }
    q->prev_d = d;
    q->prev_e = e;
    q->history = 2;
  } else {
    q->history = 1;
  }
  q->prev_x = x_u;
  q->prev_q = q_u;

  if (q->sign == 0) {
    return phase_ps;
  }
  q->corrected++;
  return q->sign > 0 ? phase_ps - qps : phase_ps + qps;
}
