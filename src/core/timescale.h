/*
 * Arithmetic of the local timescale on a tick counter at the system clock
 * (core/clock.h: 70 MHz, or 100 or 200 MHz as a build option).
 *
 * Phase from 16-bit captures: between two GPS PPS captures exactly
 * k * f + d ticks pass, where d is the phase change (|d| << 2^15 for any
 * usable oscillator: 32767 ticks are 468 us at 70 MHz, 328 us at 100 MHz,
 * 164 us at 200 MHz).
 * With m = f mod 2^16 (7552 at 70 MHz, 57600 at 100 MHz, 49664 at 200 MHz),
 * d = int16(cap - prev - k * m). This needs no
 * overflow counting and no interrupt latency guarantee: the capture
 * register holds the value until it is read, so the interrupt may run late,
 * e.g. while flash is being erased.
 *
 * The number of seconds k between captures comes from the millisecond
 * clock. A second, latency-dependent estimate of the phase (from the
 * absolute 32-bit output timebase) is used only as a cross-check: if the
 * two disagree by more than the 16-bit range for several seconds, the
 * tracker resynchronises to it.
 */
#ifndef TIMESCALE_H
#define TIMESCALE_H

#include "clock.h"

#include <stdbool.h>
#include <stdint.h>

#define TS_TICKS_PER_SECOND ZQ_SYSCLK_HZ
// Beyond this gap d could exceed the 16-bit range at 1 ppm (468 s at
// 70 MHz, 328 s at 100 MHz, 164 s at 200 MHz), with some margin: 400 s,
// 280 s and 140 s
#define TS_MAX_GAP_S (28000 / ZQ_SYSCLK_MHZ)
#define TS_MISMATCH_LIMIT 3

// Phase change in ticks between two captures `seconds` apart.
int32_t ts_phase_delta(uint16_t cap, uint16_t prev_cap, uint32_t seconds);

// Conversions; 1 tick = 1e6 / f[MHz] ps (14285.714 ps at 70 MHz, 10000 ps
// at 100 MHz, 5000 ps at 200 MHz), rounded
int64_t ts_ticks_to_ps(int64_t ticks);
int64_t ts_ps_to_ticks(int64_t ps);

// Splits a PPS output offset into whole ticks for the output compare and
// the remainder below one tick (|*rest_ps| <= half a tick), which the loop
// takes as its phase target: ticks * tick + rest = offset_ps (to 1 ps)
void ts_offset_split(int32_t offset_ps, int32_t *ticks, int32_t *rest_ps);

// Reduces a tick difference to (-f/2, f/2], i.e. modulo one second
int64_t ts_wrap_second(int64_t ticks);

// Raw capture data from the driver
typedef struct {
  uint16_t cap16;          // TIM1 capture register
  uint32_t ms;             // millisecond clock when the capture was read
  int64_t phase_abs_ticks; // latency-dependent phase estimate, (-f/2, f/2]
  bool overcapture;        // a capture was lost before this one was read
} ts_raw_t;

typedef enum {
  TS_OK,     // *phase and *seconds valid, phase continuous with the previous
  TS_FIRST,  // first capture or resynchronised: phase valid, but not continuous
  TS_IGNORE, // second capture within the same second (glitch): no output
} ts_result_t;

typedef struct {
  bool init;
  uint16_t prev_cap;
  uint32_t prev_ms;
  int64_t phase; // continuous phase in ticks
  uint8_t mismatch;
  uint32_t resyncs; // diagnostics
} ts_tracker_t;

void ts_tracker_reset(ts_tracker_t *t);
ts_result_t ts_track(ts_tracker_t *t, const ts_raw_t *raw, int64_t *phase_ticks,
                     uint32_t *seconds);
// Shift the phase by a timescale step (the driver moves the output edges)
void ts_tracker_step(ts_tracker_t *t, int64_t step_ticks);

/*
 * Arming of an output edge at absolute time `t` of the 32-bit output
 * timebase (TIM2 counts the overflows of TIM3): the compare interrupt of
 * TIM2 at the start of overflow period `wrap` loads `compare` into the TIM3
 * output compare. If `compare` is small, that interrupt could come after
 * the match; then the edge is armed one period earlier (`early`) and the
 * driver waits until TIM3 has passed TS_ARM_MIN before loading `compare`,
 * so the match happens in the following period.
 */
// ticks: 58 us at 70 MHz, 41 us at 100 and 200 MHz, more than the worst
// interrupt latency outside flash writes
#define TS_ARM_MIN (ZQ_SYSCLK_MHZ > 100 ? 8192 : 4096)

typedef struct {
  uint16_t wrap;
  uint16_t compare;
  bool early;
} ts_arm_t;

ts_arm_t ts_arm_plan(uint32_t t);

/*
 * Output edges per second: a list of (offset from the second boundary,
 * level) in increasing offset order, the first one at offset 0 rising (the
 * on-time edge). PPS: rise at 0, fall after the pulse width (100 ms by
 * default); pulse-width codes such as IRIG-H differ only in the list.
 *
 * ts_schedule_next() picks the next edge to arm: the following entry of
 * the list, or, after the last one, the first entry of the next second,
 * whose boundary is the previous one plus one second minus the pending
 * timescale step (consumed here). The TIM2 compare that arms the edge must
 * lie at least two overflow periods ahead of `now` (a closer one could be
 * passed before it is set, and would then only match after the 16-bit
 * period counter wraps, 61 s later). An edge that is too close is skipped:
 * after the last edge of a second the scheduler moves on to the next
 * second. If a skipped edge was a falling one, force_low tells the driver
 * to set the output low at once, so it cannot stay high.
 */
#define TS_MAX_EDGES 4

typedef struct {
  int32_t offset; // ticks from the second boundary, 0 <= offset < one second
  bool high;      // level after the edge
} ts_edge_t;

typedef struct {
  ts_edge_t edge[TS_MAX_EDGES];
  uint8_t n;
} ts_pattern_t;

// PPS: rising at the boundary, falling after pulse_ms
void ts_pattern_pps(ts_pattern_t *p, uint32_t pulse_ms);

typedef struct {
  uint32_t boundary; // boundary of the second the next edge belongs to
  uint8_t index;     // that edge's index in the pattern
} ts_sched_t;

typedef struct {
  ts_arm_t arm;
  bool high;      // level to set on the match
  bool first;     // the on-time edge (index 0)
  bool force_low; // a falling edge was skipped: set the output low now
} ts_next_t;

// Called with s->index pointing past the edge just armed (or at the pattern
// size to start a new second). `output_offset` shifts all edges.
ts_next_t ts_schedule_next(ts_sched_t *s, const ts_pattern_t *p,
                           int32_t output_offset, int32_t *pending_step,
                           uint32_t now);

#endif
