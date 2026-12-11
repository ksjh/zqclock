/*
 * Arithmetic of the local timescale on a tick counter at the system clock
 * (core/clock.h: 70 MHz, or 100 MHz as a build option).
 *
 * Phase from 16-bit captures: between two GPS PPS captures exactly
 * k * f + d ticks pass, where d is the phase change (|d| << 2^15 for any
 * usable oscillator: 32767 ticks are 468 us at 70 MHz, 328 us at 100 MHz).
 * With m = f mod 2^16 (7552 at 70 MHz, 57600 at 100 MHz),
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
// 70 MHz, 328 s at 100 MHz, with some margin)
#define TS_MAX_GAP_S        (ZQ_SYSCLK_MHZ == 70 ? 400 : 280)
#define TS_MISMATCH_LIMIT   3

// Phase change in ticks between two captures `seconds` apart.
int32_t ts_phase_delta(uint16_t cap, uint16_t prev_cap, uint32_t seconds);

// Conversions; 1 tick = 1e6 / f[MHz] ps (14285.714 ps at 70 MHz, 10000 ps
// at 100 MHz), rounded
int64_t ts_ticks_to_ps(int64_t ticks);
int64_t ts_ps_to_ticks(int64_t ps);

// Reduces a tick difference to (-f/2, f/2], i.e. modulo one second
int64_t ts_wrap_second(int64_t ticks);

// Raw capture data from the driver
typedef struct {
    uint16_t cap16;           // TIM1 capture register
    uint32_t ms;              // millisecond clock when the capture was read
    int64_t  phase_abs_ticks; // latency-dependent phase estimate, (-f/2, f/2]
    bool     overcapture;     // a capture was lost before this one was read
} ts_raw_t;

typedef enum {
    TS_OK,     // *phase and *seconds valid, phase continuous with the previous
    TS_FIRST,  // first capture or resynchronised: phase valid, but not continuous
    TS_IGNORE, // second capture within the same second (glitch): no output
} ts_result_t;

typedef struct {
    bool     init;
    uint16_t prev_cap;
    uint32_t prev_ms;
    int64_t  phase;   // continuous phase in ticks
    uint8_t  mismatch;
    uint32_t resyncs; // diagnostics
} ts_tracker_t;

void        ts_tracker_reset(ts_tracker_t* t);
ts_result_t ts_track(ts_tracker_t* t, const ts_raw_t* raw, int64_t* phase_ticks, uint32_t* seconds);
// Shift the phase by a timescale step (the driver moves the output edges)
void        ts_tracker_step(ts_tracker_t* t, int64_t step_ticks);

/*
 * Arming of an output edge at absolute time `t` of the 32-bit output
 * timebase (TIM2 counts the overflows of TIM3): the compare interrupt of
 * TIM2 at the start of overflow period `wrap` loads `compare` into the TIM3
 * output compare. If `compare` is small, that interrupt could come after
 * the match; then the edge is armed one period earlier (`early`) and the
 * driver waits until TIM3 has passed TS_ARM_MIN before loading `compare`,
 * so the match happens in the following period.
 */
#define TS_ARM_MIN 4096 // ticks, 58 us: more than the worst interrupt latency outside flash writes

typedef struct {
    uint16_t wrap;
    uint16_t compare;
    bool     early;
} ts_arm_t;

ts_arm_t ts_arm_plan(uint32_t t);

#endif
