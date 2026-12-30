#include "mh2103.h"

#include "core/settings.h"
#include "stm32f1xx.h"

// The boot ROM up to the values that differ from chip to chip, and its
// CRC-32 as measured on two boards (ksjh/bluepill-tests)
#define BOOT_ROM_ADDRESS 0x1FFFF000u
#define BOOT_ROM_SIZE 0x7D0u
#define BOOT_ROM_CRC 0xF95C9F8Bu

// Registers, keys and the steps in mh2103_set_pll() follow
// _2514_RCC_PLLConfig() of the project Saco-de-patatas/2514F062-Template on
// GitHub (Apache-2.0). They are not documented by the manufacturer.
#define REG32(address) (*(volatile uint32_t *)(address))
#define SYSCFG_CLOCK REG32(0x400210F0u)
#define SYSCFG_LOCK REG32(0x40016C00u)
#define FLASH_LOCK REG32(0x4002228Cu)
#define SYSCFG_KEY1 0xA8561D89u
#define SYSCFG_KEY2 0x308684D1u
#define SYSCFG_KEY3 0xD9A25E3Au
#define FLASH_KEY 0xA5A5A5A5u
// Holds the address of the clock routine in ROM
#define SET_CLOCK_POINTER REG32(0x1FFFD014u)
#define FLASH_HALF_SPEED 1u
// Fifth bit of the PLL factor
#define CFGR_PLLMUL_HIGH (1u << 27)

typedef void (*set_clock_t)(uint32_t source, uint32_t pll, uint32_t flash_div);

bool mh2103_detect(void) {
  return settings_crc32((const uint8_t *)BOOT_ROM_ADDRESS, BOOT_ROM_SIZE) ==
         BOOT_ROM_CRC;
}

void mh2103_set_pll(uint32_t factor) {
  const uint32_t pll =
      CFGR_PLLMUL_HIGH | ((factor - 17u) << RCC_CFGR_PLLMULL_Pos);

  // No interrupt while the ROM routine changes the flash timing
  const uint32_t primask = __get_PRIMASK();
  __disable_irq();
  SYSCFG_CLOCK = 1;
  SYSCFG_LOCK = SYSCFG_KEY1;
  SYSCFG_LOCK = SYSCFG_KEY2;
  SYSCFG_LOCK = SYSCFG_KEY3;
  FLASH_LOCK = FLASH_KEY;

  ((set_clock_t)SET_CLOCK_POINTER)(RCC_CFGR_PLLSRC, pll, FLASH_HALF_SPEED);
  RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_PLLXTPRE) | RCC_CFGR_PLLSRC;

  // Writing the inverted keys locks the registers again
  SYSCFG_CLOCK = 0;
  SYSCFG_LOCK = ~SYSCFG_KEY1;
  SYSCFG_LOCK = ~SYSCFG_KEY2;
  SYSCFG_LOCK = ~SYSCFG_KEY3;
  FLASH_LOCK = ~FLASH_KEY;
  __set_PRIMASK(primask);
}
