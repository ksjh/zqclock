#include "flash.h"

#include "board.h"

static void unlock(void) {
  if (FLASH->CR & FLASH_CR_LOCK) {
    FLASH->KEYR = 0x45670123u;
    FLASH->KEYR = 0xCDEF89ABu;
  }
}

static bool wait_done(void) {
  while (FLASH->SR & FLASH_SR_BSY) {
  }
  const uint32_t sr = FLASH->SR;
  FLASH->SR =
      FLASH_SR_EOP | FLASH_SR_PGERR | FLASH_SR_WRPRTERR; // write 1 to clear
  return !(sr & (FLASH_SR_PGERR | FLASH_SR_WRPRTERR));
}

static bool is_settings_page(uint32_t address) {
  return address >= FLASH_SETTINGS_PAGE0 &&
         address < FLASH_SETTINGS_PAGE1 + FLASH_PAGE_SIZE;
}

bool flash_erase_page(uint32_t address) {
  if (!is_settings_page(address)) {
    return false;
  }
  unlock();
  (void)wait_done();
  FLASH->CR |= FLASH_CR_PER;
  FLASH->AR = address;
  FLASH->CR |= FLASH_CR_STRT;
  const bool ok = wait_done();
  FLASH->CR &= ~FLASH_CR_PER;
  FLASH->CR |= FLASH_CR_LOCK;
  return ok;
}

bool flash_program(uint32_t address, const uint8_t *data, uint32_t len) {
  if (!is_settings_page(address) || !is_settings_page(address + len - 1u) ||
      (address | len) & 1u) {
    return false;
  }
  unlock();
  (void)wait_done();
  bool ok = true;
  FLASH->CR |= FLASH_CR_PG;
  for (uint32_t i = 0; i < len && ok; i += 2) {
    *(volatile uint16_t *)(address + i) =
        (uint16_t)(data[i] | (data[i + 1] << 8));
    ok = wait_done();
  }
  FLASH->CR &= ~FLASH_CR_PG;
  FLASH->CR |= FLASH_CR_LOCK;
  return ok;
}
