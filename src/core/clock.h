/*
 * System clock chosen at build time: ZQ_SYSCLK_MHZ = 70 (default, PLL x7)
 * or 100 (PLL x10, as the stock firmware runs) from the 10 MHz OCXO.
 *
 * All timers count at this rate, so it is also the capture resolution
 * (14.3 ns at 70 MHz, 10 ns at 100 MHz). 100 MHz is beyond the 72 MHz
 * specification of the STM32F103, and APB1 then runs at 50 MHz instead
 * of at most 36 MHz (it must stay at SYSCLK/2 so that TIM2/TIM3 count at
 * the full rate). The stock firmware runs like this; the margin over
 * temperature and supply is not specified.
 */
#ifndef ZQ_CLOCK_H
#define ZQ_CLOCK_H

#ifndef ZQ_SYSCLK_MHZ
#define ZQ_SYSCLK_MHZ 70
#endif

#if ZQ_SYSCLK_MHZ != 70 && ZQ_SYSCLK_MHZ != 100
#error "ZQ_SYSCLK_MHZ must be 70 or 100"
#endif

#define ZQ_SYSCLK_HZ ((long)ZQ_SYSCLK_MHZ * 1000000L)

#endif
