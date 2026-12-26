/*
 * Frequency check of the HSE after a start in crystal mode.
 *
 * With the factory wiring the OCXO reaches OSC_IN only through the
 * Bluepill's 8 MHz crystal. HSE bypass needs a logic swing at OSC_IN, which
 * this coupling does not give on every board; the crystal oscillator copes
 * with less, as in the stock firmware. In crystal mode, however, the
 * oscillator can also start on the crystal's own 8 MHz and ignore the OCXO.
 * The two are told apart against the internal RC oscillator (HSI, 8 MHz,
 * a few percent at most): the RTC, clocked by HSE / 128, counts its
 * prescaler while the CPU, still on HSI, counts its cycles.
 */
#ifndef HSE_CHECK_H
#define HSE_CHECK_H

#include <stdbool.h>
#include <stdint.h>

#define HSE_CHECK_HSI_HZ 8000000L
// RTC clock source HSE / 128
#define HSE_CHECK_RTC_DIV 128
// accepted as the 10 MHz OCXO: midway to 8 MHz below, 10 % above
#define HSE_CHECK_MIN_HZ 9000000L
#define HSE_CHECK_MAX_HZ 11000000L
// measuring window: 100 ms of HSI, 7812 RTC ticks at 10 MHz, 6250 at 8 MHz
#define HSE_CHECK_WINDOW_CYCLES (HSE_CHECK_HSI_HZ / 10)

// RTC ticks between two readings of the down-counting prescaler, which
// reloads every `period` ticks (less than one period apart)
uint32_t hse_check_div_ticks(uint32_t div_first, uint32_t div_last,
                             uint32_t period);

// HSE frequency in Hz from `rtc_ticks` of HSE / 128 counted in
// `hsi_cycles` cycles of the HSI; 0 if `hsi_cycles` is 0
long hse_check_hz(uint32_t rtc_ticks, uint32_t hsi_cycles);

// True if the frequency is the 10 MHz OCXO's
bool hse_check_is_ocxo(uint32_t rtc_ticks, uint32_t hsi_cycles);

#endif
