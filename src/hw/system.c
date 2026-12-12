#include "system.h"

#include "board.h"

static volatile uint32_t ms_counter;
static void (*hook)(void);
static volatile bool clock_lost;

static char reset_cause = 'U';

static void read_reset_cause(void)
{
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
}

char system_reset_cause(void) { return reset_cause; }

void system_watchdog_start(void)
{
    read_reset_cause();
    DBGMCU->CR |= DBGMCU_CR_DBG_IWDG_STOP;
    IWDG->KR  = 0xCCCCu; // start (also starts LSI)
    IWDG->KR  = 0x5555u; // unlock PR and RLR
    IWDG->PR  = 5u;      // /128: 3.2 ms per count at 40 kHz, 4 s with the reload below
    IWDG->RLR = 1250u - 1u;
    // The new values reach the LSI domain within a few LSI cycles; until
    // then the default timeout (/4, 4095: about 0.4 s) applies
    for (uint32_t i = 0; (IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) && i < 100000u; i++) {
    }
    IWDG->KR = 0xAAAAu; // reload
}

void system_watchdog_kick(void) { IWDG->KR = 0xAAAAu; }

bool system_clock_init(void)
{
    // 10 MHz square wave from the OCXO on OSC_IN: bypass the crystal driver
    RCC->CR |= RCC_CR_HSEBYP;
    RCC->CR |= RCC_CR_HSEON;
    for (uint32_t i = 0; !(RCC->CR & RCC_CR_HSERDY); i++) {
        if (i > 200000u) { // some 100 ms on HSI
            RCC->CR &= ~(RCC_CR_HSEON | RCC_CR_HSEBYP);
            SystemCoreClock = 8000000u;
            return false;
        }
    }

    // Two flash wait states (> 48 MHz; specified up to 72 MHz, the stock
    // firmware also runs 100 MHz with them)
    FLASH->ACR = FLASH_ACR_PRFTBE | FLASH_ACR_LATENCY_2;

    // PLL = HSE x 7 (70 MHz) or x 10 (100 MHz); AHB /1, APB2 /1, APB1 /2
    // (35 MHz within the 36 MHz maximum, or 50 MHz beyond it: APB1 must stay
    // at SYSCLK/2 for TIM2/TIM3 to count at the full rate)
#if ZQ_SYSCLK_MHZ == 100
    const uint32_t pllmul = RCC_CFGR_PLLMULL10;
#else
    const uint32_t pllmul = RCC_CFGR_PLLMULL7;
#endif
    RCC->CFGR = RCC_CFGR_PLLSRC | pllmul | RCC_CFGR_HPRE_DIV1 | RCC_CFGR_PPRE2_DIV1 | RCC_CFGR_PPRE1_DIV2;
    RCC->CR |= RCC_CR_PLLON;
    while (!(RCC->CR & RCC_CR_PLLRDY)) {
    }
    RCC->CFGR |= RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) {
    }
    SystemCoreClock = BOARD_HCLK_HZ;

    // Clock security system: detects a failing 10 MHz from now on
    RCC->CR |= RCC_CR_CSSON;
    return true;
}

void NMI_Handler(void)
{
    if (RCC->CIR & RCC_CIR_CSSF) {
        // The hardware has already switched SYSCLK to HSI (8 MHz) and
        // stopped HSE and the PLL. Keep the millisecond clock right.
        RCC->CIR |= RCC_CIR_CSSC;
        SystemCoreClock = 8000000u;
        SysTick->LOAD   = SystemCoreClock / 1000u - 1u;
        SysTick->VAL    = 0;
        clock_lost      = true;
    }
}

bool system_clock_lost(void) { return clock_lost; }

bool system_hse_probe(void)
{
    if (!(RCC->CR & RCC_CR_HSEON)) {
        RCC->CR |= RCC_CR_HSEBYP;
        RCC->CR |= RCC_CR_HSEON;
    }
    return (RCC->CR & RCC_CR_HSERDY) != 0;
}

void system_tick_init(void (*tick_hook)(void))
{
    hook = tick_hook;
    SysTick->LOAD = SystemCoreClock / 1000u - 1u;
    SysTick->VAL  = 0;
    NVIC_SetPriority(SysTick_IRQn, 3); // lowest of the interrupts used
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}

void SysTick_Handler(void)
{
    ms_counter++;
    if (hook) {
        hook();
    }
}

uint32_t system_ms(void) { return ms_counter; }

// Busy wait on the SysTick down-counter (works on clones without DWT)
void delay_us(uint32_t us)
{
    const uint32_t reload  = SysTick->LOAD + 1u;
    uint32_t       remain  = us * (SystemCoreClock / 1000000u);
    uint32_t       last    = SysTick->VAL;
    while (remain > 0) {
        const uint32_t now     = SysTick->VAL;
        const uint32_t elapsed = (last >= now) ? last - now : last + reload - now;
        last                   = now;
        remain                 = (elapsed >= remain) ? 0 : remain - elapsed;
    }
}

void delay_ms(uint32_t ms)
{
    while (ms--) {
        delay_us(1000);
    }
}
