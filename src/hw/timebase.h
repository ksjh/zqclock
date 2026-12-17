/*
 * Timebase: PPS capture, PPS output, EFC and contrast PWM.
 *
 * TIM1  system clock, free-running 16 bit. CH1 captures the GPS PPS (PA8),
 *       CH2 is the EFC PWM (PA9), CH3 the contrast PWM (PA10). Its counter
 *       enable is TRGO, which starts TIM3 in the same cycle.
 * TIM3  system clock, free-running 16 bit, started by TIM1 (trigger mode). CH4
 *       drives the PPS output (PB1) by output compare. TRGO = update.
 * TIM2  counts TIM3 overflows (external clock mode 1 from ITR2), so
 *       TIM2:TIM3 is a 32-bit timebase at the system clock (wraps every
 *       61 s at 70 MHz, 43 s at 100 MHz). The CH1
 *       compare interrupt arms each output edge, rising and falling, in the
 *       overflow period of the edge (see ts_arm_plan, ts_schedule_next), so
 *       both are placed to the tick; the width is set per second
 *       (default 100 ms).
 *
 * Local timescale: second boundaries every TS_TICKS_PER_SECOND ticks of
 * TIM2:TIM3. The output edge is a boundary plus the configured offset. TIM3
 * runs a few ticks behind TIM1 (trigger delay); this constant is part of that
 * offset.
 *
 * Interrupt priorities: TIM2 (arming) 0, TIM1 (capture) 1, SysTick 3.
 * Flash erase stalls the CPU, interrupts included, for ~20-40 ms, so
 * settings are only written 600-750 ms after an on-time edge was armed
 * (timebase_edge_ms), when every pulse of that second has been armed
 * (the last, IRIG-H's 800 ms marker, at ~798 ms) and the next PPS capture
 * is ~400 ms away.
 */
#ifndef TIMEBASE_H
#define TIMEBASE_H

#include "core/timescale.h"
#include <stdbool.h>
#include <stdint.h>

void timebase_init(uint16_t pwm, uint8_t contrast_percent);

// Latest GPS PPS capture; true if new since the last call
bool timebase_poll_capture(ts_raw_t *raw);

// Moves the local timescale by step_ticks (phase += step_ticks); the output
// edges follow from the next unarmed edge on
void timebase_step(int64_t step_ticks);

void timebase_set_pwm(uint16_t pwm);
void timebase_set_contrast(uint8_t percent);
void timebase_set_output_offset(int32_t ticks);

// Increments when an on-time (rising) output edge has been armed (it
// occurs within ~1 ms)
uint32_t timebase_edge_count(void);
// system_ms() when the latest on-time edge was armed (~1-2 ms before it)
uint32_t timebase_edge_ms(void);

// Pulse width for the on-time edge whose timebase_edge_count() value will be
// `edge` (e.g. the current count + 1), for pulse-width codes such as IRIG-H.
// Every other edge gets the default width. Widths from 2 ms (two TIM3
// overflow periods, see ts_schedule_next) to 999 ms.
void timebase_set_pulse_ms(uint32_t edge, uint16_t ms);
// Default pulse width (100 ms at start-up); from the next unarmed pulse on
void timebase_set_pulse_default_ms(uint16_t ms);

// Stops the PPS output (low) and the capture after a clock failure; the
// PWM outputs keep their duty cycle, so EFC and contrast stay as they were.
void timebase_halt(void);

#endif
