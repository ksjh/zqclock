#include "system.h"

#include "board.h"
#include "core/clock_note.h"
#include "core/hse_check.h"
#include "mh2103.h"

static volatile uint32_t ms_counter;
static void (*hook)(void);
static volatile bool clock_lost;

static char reset_cause = 'U';

// Clock failures and the preferred HSE mode, kept across restarts
static clock_note_t note __attribute__((section(".noinit")));

static void read_reset_cause(void) {
  const uint32_t csr = RCC->CSR;
  // Order matters: an internal reset also pulls NRST and sets PINRSTF,
  // and power-on sets PINRSTF too
  reset_cause = (csr & (RCC_CSR_IWDGRSTF | RCC_CSR_WWDGRSTF)) ? 'W'
                : (csr & RCC_CSR_SFTRSTF)                     ? 'S'
                : (csr & RCC_CSR_PORRSTF)                     ? 'P'
                : (csr & RCC_CSR_LPWRRSTF)                    ? 'L'
                : (csr & RCC_CSR_PINRSTF)                     ? 'X'
                                                              : 'U';
  RCC->CSR |= RCC_CSR_RMVF;
  clock_note_boot(&note, reset_cause == 'P');
}

char system_reset_cause(void) { return reset_cause; }

void system_watchdog_start(void) {
  read_reset_cause();
  DBGMCU->CR |= DBGMCU_CR_DBG_IWDG_STOP;
  // start (also starts LSI)
  IWDG->KR = 0xCCCCu;
  // unlock PR and RLR
  IWDG->KR = 0x5555u;
  // /128: 3.2 ms per count at 40 kHz, 4 s with the reload below
  IWDG->PR = 5u;
  IWDG->RLR = 1250u - 1u;
  // The new values reach the LSI domain within a few LSI cycles; until
  // then the default timeout (/4, 4095: about 0.4 s) applies
  for (uint32_t i = 0; (IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) && i < 100000u;
       i++) {
  }
  // reload
  IWDG->KR = 0xAAAAu;
}

void system_watchdog_kick(void) { IWDG->KR = 0xAAAAu; }

// Bounded waits for the HSE (on HSI): some 100 ms, and for HSE off
#define HSE_READY_LOOPS 200000u
#define HSE_OFF_LOOPS 10000u
// RTC prescaler period after a backup domain reset (PRL = 0x8000)
#define RTC_DIV_PERIOD 0x8001u
// crystal oscillator settling before the check, 10 ms of HSI
#define HSE_SETTLE_CYCLES (HSE_CHECK_HSI_HZ / 100)
// limit for each wait on the RTC, 10 ms of HSI (its clock ticks every
// 12.8 us at 10 MHz)
#define RTC_WAIT_CYCLES (HSE_CHECK_HSI_HZ / 100)

static void hse_off(void) {
  RCC->CR &= ~RCC_CR_HSEON;
  for (uint32_t i = 0; (RCC->CR & RCC_CR_HSERDY) && i < HSE_OFF_LOOPS; i++) {
  }
}

// HSEBYP may only change while the HSE is off
static void hse_on(bool bypass) {
  if (bypass) {
    RCC->CR |= RCC_CR_HSEBYP;
  } else {
    RCC->CR &= ~RCC_CR_HSEBYP;
  }
  RCC->CR |= RCC_CR_HSEON;
}

static bool hse_start(bool bypass) {
  hse_off();
  hse_on(bypass);
  for (uint32_t i = 0; i < HSE_READY_LOOPS; i++) {
    if (RCC->CR & RCC_CR_HSERDY) {
      return true;
    }
  }
  hse_off();
  return false;
}

// CPU cycles, counted by polling SysTick (which runs at the CPU clock,
// HSI here, whatever its reload value; works on clones without DWT)
typedef struct {
  uint32_t last;
  uint32_t total;
} cycles_t;

static uint32_t cycles_now(cycles_t *c) {
  const uint32_t reload = SysTick->LOAD + 1u;
  const uint32_t now = SysTick->VAL;
  c->total += (c->last >= now) ? c->last - now : c->last + reload - now;
  c->last = now;
  return c->total;
}

static uint32_t rtc_div(void) {
  for (;;) {
    const uint32_t low = RTC->DIVL;
    const uint32_t high = RTC->DIVH & 0xFu;
    if (RTC->DIVL == low) {
      return (high << 16) | low;
    }
  }
}

// Waits for the next step of the RTC prescaler; false after RTC_WAIT_CYCLES
static bool rtc_next(cycles_t *c, uint32_t *div, uint32_t *at) {
  const uint32_t from = rtc_div();
  const uint32_t start = cycles_now(c);
  while (cycles_now(c) - start < RTC_WAIT_CYCLES) {
    const uint32_t d = rtc_div();
    if (d != from) {
      *div = d;
      *at = c->total;
      return true;
    }
  }
  return false;
}

// Frequency of the last crystal-mode start, 0 if it could not be measured
static long hse_hz;

long system_hse_hz(void) { return hse_hz; }

// Is the running HSE the 10 MHz OCXO? Measured against HSI (core/hse_check.h)
// with the RTC on HSE / 128; the backup domain is not used otherwise and is
// reset before and after.
static bool hse_is_ocxo(void) {
  const bool tick_off = !(SysTick->CTRL & SysTick_CTRL_ENABLE_Msk);
  if (tick_off) {
    SysTick->LOAD = SysTick_LOAD_RELOAD_Msk;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
  }
  cycles_t c = {SysTick->VAL, 0};
  while (cycles_now(&c) < HSE_SETTLE_CYCLES) {
  }

  RCC->APB1ENR |= RCC_APB1ENR_PWREN | RCC_APB1ENR_BKPEN;
  // the clocks are on once the register reads back
  (void)RCC->APB1ENR;
  PWR->CR |= PWR_CR_DBP;
  // write access to the backup domain takes a moment; without it the
  // writes below are lost
  const uint32_t start = cycles_now(&c);
  while (!(PWR->CR & PWR_CR_DBP) && cycles_now(&c) - start < RTC_WAIT_CYCLES) {
  }
  RCC->BDCR = RCC_BDCR_BDRST;
  RCC->BDCR = 0;
  RCC->BDCR = RCC_BDCR_RTCSEL_HSE;
  RCC->BDCR |= RCC_BDCR_RTCEN;
  RTC->CRL &= ~RTC_CRL_RSF;

  bool ocxo = false;
  hse_hz = 0;
  while (!(RTC->CRL & RTC_CRL_RSF) &&
         cycles_now(&c) - start < 2 * RTC_WAIT_CYCLES) {
  }
  uint32_t div0, at0, div1, at1;
  if ((RTC->CRL & RTC_CRL_RSF) && rtc_next(&c, &div0, &at0)) {
    while (cycles_now(&c) - at0 < HSE_CHECK_WINDOW_CYCLES) {
    }
    if (rtc_next(&c, &div1, &at1)) {
      const uint32_t ticks = hse_check_div_ticks(div0, div1, RTC_DIV_PERIOD);
      hse_hz = hse_check_hz(ticks, at1 - at0);
      ocxo = hse_check_is_ocxo(ticks, at1 - at0);
    }
  }

  RCC->BDCR |= RCC_BDCR_BDRST;
  RCC->BDCR &= ~RCC_BDCR_BDRST;
  PWR->CR &= ~PWR_CR_DBP;
  RCC->APB1ENR &= ~(RCC_APB1ENR_PWREN | RCC_APB1ENR_BKPEN);
  if (tick_off) {
    SysTick->CTRL = 0;
  }
  return ocxo;
}

bool system_clock_prefers_crystal(void) { return note.prefer_crystal != 0; }

uint8_t system_clock_failures(void) { return note.failures; }

void system_clock_note_lost(void) {
  clock_note_failed(&note, note.crystal != 0, system_ms());
}

bool system_clock_unusable(void) { return clock_note_unusable(&note); }

void system_clock_use_hse(void) {
  clock_note_switching(&note, !(RCC->CR & RCC_CR_HSEBYP));
  // Flash wait states: 2 are specified for 48 to 72 MHz. At 100 MHz they
  // leave a genuine chip less than 10 % margin; 3 is reserved in the
  // reference manual, but takes effect there and has at least 10 % margin.
  // FLASH_ACR_LATENCY_2 is bit 2 of the field, i.e. 4 wait states.
  // The MH2103A family ignores the setting; mh2103_set_pll() sets its flash
  // timing instead.
#if ZQ_SYSCLK_MHZ == 200
  const uint32_t wait_states = 0;
#elif ZQ_SYSCLK_MHZ == 100
  const uint32_t wait_states = 3;
#else
  const uint32_t wait_states = 2;
#endif
  FLASH->ACR = FLASH_ACR_PRFTBE | (wait_states << FLASH_ACR_LATENCY_Pos);

  // PLL = HSE x 7 (70 MHz), x 10 (100 MHz) or x 20 (200 MHz); AHB /1,
  // APB2 /1, APB1 /2 (35 MHz within the 36 MHz maximum of the STM32F103, or
  // 50 MHz beyond it: APB1 must stay at SYSCLK/2 for TIM2/TIM3 to count at
  // the full rate)
  const uint32_t buses =
      RCC_CFGR_HPRE_DIV1 | RCC_CFGR_PPRE2_DIV1 | RCC_CFGR_PPRE1_DIV2;
#if ZQ_SYSCLK_MHZ == 200
  mh2103_set_pll(ZQ_SYSCLK_MHZ / 10);
  // Keep what the ROM routine has set
  RCC->CFGR =
      (RCC->CFGR & ~(RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2)) | buses;
#elif ZQ_SYSCLK_MHZ == 100
  RCC->CFGR = RCC_CFGR_PLLSRC | RCC_CFGR_PLLMULL10 | buses;
#else
  RCC->CFGR = RCC_CFGR_PLLSRC | RCC_CFGR_PLLMULL7 | buses;
#endif
  RCC->CR |= RCC_CR_PLLON;
  while (!(RCC->CR & RCC_CR_PLLRDY)) {
  }
  RCC->CFGR |= RCC_CFGR_SW_PLL;
  while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) {
  }
  SystemCoreClock = BOARD_HCLK_HZ;

  // Clock security system: detects a failing 10 MHz from now on
  RCC->CR |= RCC_CR_CSSON;
  clock_note_switched(&note);
}

clock_start_t system_clock_init(void) {
  // First HSE bypass: the OCXO's square wave drives OSC_IN directly. If it
  // does not start, crystal mode (factory wiring through the 8 MHz crystal),
  // accepted only if the oscillator follows the OCXO. After a clock failure
  // in bypass mode since power-up only crystal mode: it may start slowly,
  // so bypass has to wait for system_hse_probe().
  clock_start_t r;
  if (ZQ_SYSCLK_MHZ > 100 && !mh2103_detect()) {
    // The PLL of other chips ends at x 16, and they lack the ROM routine
    r = CLOCK_CHIP;
  } else if (note.prefer_crystal) {
    r = !hse_start(false) ? CLOCK_NONE
        : hse_is_ocxo()   ? CLOCK_CRYSTAL
                          : CLOCK_WRONG;
  } else if (hse_start(true)) {
    r = CLOCK_BYPASS;
  } else if (!hse_start(false)) {
    r = CLOCK_NONE;
  } else if (!hse_is_ocxo()) {
    r = CLOCK_WRONG;
  } else if (hse_start(true)) {
    // The 10 MHz may have appeared only after the first bypass attempt: try
    // it again, so that the mode does not depend on when it did
    r = CLOCK_BYPASS;
  } else if (hse_start(false) && hse_is_ocxo()) {
    r = CLOCK_CRYSTAL;
  } else {
    // started once, but not again in this short time: system_hse_probe()
    r = CLOCK_NONE;
  }
  if (r == CLOCK_NONE || r == CLOCK_WRONG || r == CLOCK_CHIP) {
    hse_off();
    RCC->CR &= ~RCC_CR_HSEBYP;
    SystemCoreClock = 8000000u;
    return r;
  }
  system_clock_use_hse();
  return r;
}

uint32_t system_apb1_hz(void) {
  // The only prescaler used is 2
  return RCC->CFGR & RCC_CFGR_PPRE1 ? SystemCoreClock / 2u : SystemCoreClock;
}

void NMI_Handler(void) {
  if (RCC->CIR & RCC_CIR_CSSF) {
    // The hardware has already switched SYSCLK to HSI (8 MHz) and
    // stopped HSE and the PLL. Keep the millisecond clock right.
    RCC->CIR |= RCC_CIR_CSSC;
    SystemCoreClock = 8000000u;
    SysTick->LOAD = SystemCoreClock / 1000u - 1u;
    SysTick->VAL = 0;
    clock_lost = true;
  }
}

bool system_clock_lost(void) { return clock_lost; }

// Probe calls (100 ms apart) without HSERDY before the other mode is tried.
// With the factory wiring the crystal oscillator can take long to start (the
// stock firmware waits without limit), so it is left running for 5 s.
#define PROBE_BYPASS_CALLS 2u
#define PROBE_CRYSTAL_CALLS 50u

static bool probe_bypass = true;
static uint32_t probe_calls;
static bool probe_checked;

void system_hse_probe_preferred(void) {
  hse_off();
  probe_bypass = !note.prefer_crystal;
}

clock_start_t system_hse_probe(void) {
  clock_start_t r = CLOCK_NONE;
  if (RCC->CR & RCC_CR_HSEON) {
    if (RCC->CR & RCC_CR_HSERDY) {
      if (probe_bypass) {
        return CLOCK_BYPASS;
      }
      if (probe_checked || hse_is_ocxo()) {
        probe_checked = true;
        return CLOCK_CRYSTAL;
      }
      r = CLOCK_WRONG;
    } else {
      probe_checked = false;
      probe_calls++;
      if (probe_calls <
          (probe_bypass ? PROBE_BYPASS_CALLS : PROBE_CRYSTAL_CALLS)) {
        return CLOCK_NONE;
      }
    }
    // Not usable in this mode: the other one
    hse_off();
    probe_bypass = !probe_bypass;
  }
  probe_calls = 0;
  probe_checked = false;
  hse_on(probe_bypass);
  return r;
}

void system_tick_init(void (*tick_hook)(void)) {
  hook = tick_hook;
  SysTick->LOAD = SystemCoreClock / 1000u - 1u;
  SysTick->VAL = 0;
  // Lowest of the interrupts used. Only even priorities: chips with 3
  // priority bits instead of 4 ignore the lowest one
  NVIC_SetPriority(SysTick_IRQn, 4);
  SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk |
                  SysTick_CTRL_ENABLE_Msk;
}

void SysTick_Handler(void) {
  ms_counter++;
  if (hook) {
    hook();
  }
}

uint32_t system_ms(void) { return ms_counter; }

// Busy wait on the SysTick down-counter (works on clones without DWT)
void delay_us(uint32_t us) {
  const uint32_t reload = SysTick->LOAD + 1u;
  uint32_t remain = us * (SystemCoreClock / 1000000u);
  uint32_t last = SysTick->VAL;
  while (remain > 0) {
    const uint32_t now = SysTick->VAL;
    const uint32_t elapsed = (last >= now) ? last - now : last + reload - now;
    last = now;
    remain = (elapsed >= remain) ? 0 : remain - elapsed;
  }
}

void delay_ms(uint32_t ms) {
  while (ms--) {
    delay_us(1000);
  }
}
