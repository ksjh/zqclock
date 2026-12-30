/*
 * Clock tree, SysTick millisecond clock and busy-wait delays.
 */
#ifndef SYSTEM_H
#define SYSTEM_H

#include <stdbool.h>
#include <stdint.h>

// How the HSE started (system_clock_init, system_hse_probe)
typedef enum {
  CLOCK_BYPASS,  // OCXO square wave at OSC_IN, HSE bypass
  CLOCK_CRYSTAL, // only in crystal mode, through the 8 MHz crystal; the
                 // oscillator follows the OCXO (core/hse_check.h)
  CLOCK_NONE,    // HSE does not start
  CLOCK_WRONG,   // started only in crystal mode, but not on the OCXO's
                 // 10 MHz (e.g. on the crystal's own 8 MHz), or the
                 // frequency could not be measured
  CLOCK_CHIP,    // this build does not support the chip (200 MHz build only)
} clock_start_t;

// Starts the HSE, first in bypass mode, then in crystal mode with a
// frequency check, and switches to it x7 = 70 MHz (or x10 = 100 MHz,
// x20 = 200 MHz, core/clock.h). Otherwise the MCU stays on the
// internal 8 MHz oscillator. Takes some 100 ms on HSI without the 10 MHz,
// some 120 ms more for the check of a crystal-mode start.
clock_start_t system_clock_init(void);

// Clock of APB1 (UARTs) in Hz: half the system clock, or 8 MHz on the
// internal oscillator after a failed clock start
uint32_t system_apb1_hz(void);

// SysTick at 1 kHz; `tick_hook` is called from the SysTick interrupt
void system_tick_init(void (*tick_hook)(void));

// Clock security system: if the 10 MHz fails while running, the hardware
// switches the system clock to the internal 8 MHz oscillator and raises an
// NMI; the handler adapts SysTick (so delays and system_ms keep working) and
// sets this flag. Timers and UART baud rates are then wrong.
bool system_clock_lost(void);

// Switches from the internal oscillator to the PLL on the running HSE and
// starts the clock security system. Call system_tick_init() afterwards.
void system_clock_use_hse(void);

// While running on the internal oscillator, called every 100 ms: enables the
// HSE, in turn in bypass mode (0.2 s) and in crystal mode (5 s, as the
// oscillator may start slowly), and returns CLOCK_BYPASS or CLOCK_CRYSTAL
// while it runs in one of them (a crystal-mode start is checked once, some
// 120 ms, as at start-up).
clock_start_t system_hse_probe(void);

// The next system_hse_probe() starts again with the preferred mode
void system_hse_probe_preferred(void);

// Bypass is preferred, or crystal mode after the clock failed in bypass
// since power-up (and the other way round, core/clock_note.h)
bool system_clock_prefers_crystal(void);

// Clock failures since power-up, up to 9
uint8_t system_clock_failures(void);

// The clock was lost while running: count it, and prefer the other mode
// from the next start on
void system_clock_note_lost(void);

// The clock failed several times in a row soon after the start
bool system_clock_unusable(void);

// HSE frequency in Hz measured at the last crystal-mode start (against HSI,
// so within a few percent), 0 if the measurement failed
long system_hse_hz(void);

// Independent watchdog (IWDG, from the internal LSI oscillator, so it also
// runs without the 10 MHz): resets the MCU unless system_watchdog_kick() is
// called within the timeout, nominally 4 s (/128, reload 1250 at 40 kHz).
// LSI is only specified as 30..60 kHz, so the timeout lies between 2.67 s
// and 5.33 s. The longest intended blocking is about 1.2 s: a baud rate
// change from the menu at 9600 baud drains the GPS transmit ring (512
// bytes, 0.53 s), sends the receiver commands and waits 50 ms, then drains
// the host transmit ring (another 0.53 s). Once started the watchdog cannot
// be stopped; it is frozen while a debugger halts the core.
void system_watchdog_start(void);
void system_watchdog_kick(void);

// Cause of the last reset, read by system_watchdog_start (the flags are
// then cleared): 'W' watchdog, 'S' software (restart after the 10 MHz returned,
// or factory reset), 'P' power-on, 'X' reset pin (button, programmer), 'L'
// low-power, 'U' unknown
char system_reset_cause(void);

uint32_t system_ms(void);
void delay_us(uint32_t us);
void delay_ms(uint32_t ms);

#endif
