/*
 * Clock tree, SysTick millisecond clock and busy-wait delays.
 */
#ifndef SYSTEM_H
#define SYSTEM_H

#include <stdbool.h>
#include <stdint.h>

// Switches to HSE bypass (OCXO) x7 = 70 MHz (or x10 = 100 MHz, core/clock.h). Returns false if the 10 MHz
// input is missing; the MCU then stays on the internal 8 MHz oscillator.
bool system_clock_init(void);

// SysTick at 1 kHz; `tick_hook` is called from the SysTick interrupt
void system_tick_init(void (*tick_hook)(void));

// Clock security system: if the 10 MHz fails while running, the hardware
// switches the system clock to the internal 8 MHz oscillator and raises an
// NMI; the handler adapts SysTick (so delays and system_ms keep working) and
// sets this flag. Timers and UART baud rates are then wrong.
bool system_clock_lost(void);

// While running on the internal oscillator: enables the 10 MHz input again
// and returns true once the RCC reports it ready.
bool system_hse_probe(void);

uint32_t system_ms(void);
void     delay_us(uint32_t us);
void     delay_ms(uint32_t ms);

#endif
