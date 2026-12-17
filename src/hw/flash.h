/*
 * Internal flash: the last two 1 KB pages hold the settings (the linker
 * script ends the program 2 KB earlier). Erase/program stall the CPU,
 * including interrupts, for up to ~40 ms.
 */
#ifndef FLASH_H
#define FLASH_H

#include <stdbool.h>
#include <stdint.h>

#define FLASH_SETTINGS_PAGE0 0x0800F800u
#define FLASH_SETTINGS_PAGE1 0x0800FC00u
#define FLASH_PAGE_SIZE 1024u

bool flash_erase_page(uint32_t address);
bool flash_program(uint32_t address, const uint8_t *data,
                   uint32_t len); // len even

#endif
