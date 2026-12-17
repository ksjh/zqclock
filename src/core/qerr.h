/*
 * Saw-tooth (quantization error) correction with UBX-TIM-TP.
 *
 * A u-blox timing receiver can only place its PPS edge on its own clock
 * grid; TIM-TP reports, before each pulse, how far that pulse will be off
 * (qErr, in ps). Subtracting it from the measured phase removes the
 * saw-tooth and its hanging bridges.
 *
 * Pairing: TIM-TP describes the *next* pulse. Each message is stored with
 * the time it was received; a PPS capture uses the newest message received
 * before it (at most QERR_MAX_AGE_MS earlier), and everything received
 * before the capture is then discarded.
 *
 * Sign: u-blox does not document whether qErr is to be added or
 * subtracted, so it is taken from the data. Over windows of QERR_WINDOW
 * consecutive seconds with qErr, the variance of the phase change with
 * qErr subtracted, with qErr added, and without correction is compared.
 * The saw-tooth jumps by up to its full step between seconds, so the
 * right sign removes it and the wrong one doubles it. A sign is adopted
 * if it at least halves the variance compared with the other and beats
 * no correction; it is dropped again when a later window shows the
 * corrected variance not below the uncorrected one.
 *
 * Pairing check: a regular saw-tooth (a slow ramp) changes almost the same
 * from one second to the next, so a qErr applied one pulse too early or
 * too late would also seem to help. Each window therefore also evaluates
 * the pairings shifted by one second in both directions; a sign is only
 * adopted if the unshifted pairing is clearly the best (below
 * QERR_PAIRING_MARGIN times the best shifted one), and the correction is
 * dropped if a shifted pairing turns out clearly better.
 *
 * Quiet windows (a slow saw-tooth between its jumps) make all candidates
 * look alike: the margins above then prevent both adoption and alarms, and
 * an adopted sign is only dropped if correcting makes the window more than
 * 10 % worse than not correcting.
 */
#ifndef QERR_H
#define QERR_H

#include <stdbool.h>
#include <stdint.h>

#include "units.h"

#define QERR_SLOTS 3
#define QERR_MAX_AGE_MS 1500u
#define QERR_WINDOW 60
#define QERR_PAIRING_MARGIN_PCT 80
#define QERR_SERIES 7
#define QERR_UNIT_PS 100 // statistics resolution
#define QERR_CLAMP                                                             \
  (100 * PS_PER_US /                                                           \
   QERR_UNIT_PS) // per-second change clamp: 100 us, in QERR_UNIT_PS

typedef struct {
  bool used;
  bool valid;
  uint32_t rx_ms;
  int32_t q_ps;
} qerr_entry_t;

typedef struct {
  qerr_entry_t entry[QERR_SLOTS];
  int8_t sign; // +1: phase - qErr, -1: phase + qErr, 0: no correction

  // Consecutive matched seconds: phase and qErr of the last one, and
  // the previous change d (phase) and e (qErr)
  uint8_t history;        // 0, 1 (prev valid), 2 (prev and its change valid)
  int64_t prev_x, prev_q; // in QERR_UNIT_PS
  int64_t prev_d, prev_e;
  // Window sums: index 0 raw, then for pairing lag -1/0/+1 and sign -/+
  int64_t sum[QERR_SERIES], sumsq[QERR_SERIES];
  int32_t n;
  bool pairing_suspect; // last window: a shifted pairing fitted better

  // Diagnostics
  uint32_t matched;   // captures with a valid qErr
  uint32_t corrected; // captures corrected
  int32_t last_q_ps;  // last matched qErr
  uint32_t pairing_alarms;
} qerr_t;

void qerr_init(qerr_t *q);
void qerr_on_tim_tp(qerr_t *q, uint32_t rx_ms, int32_t q_ps, bool valid);
// Phase of a PPS captured at capture_ms; returns the corrected phase
int64_t qerr_apply(qerr_t *q, uint32_t capture_ms, int64_t phase_ps);
// A second without PPS: the next capture starts a new difference
void qerr_gap(qerr_t *q);

#endif
