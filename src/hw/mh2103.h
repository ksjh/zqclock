/*
 * Clock set-up of the Megahunt MH2103A family, Cortex-M3 chips compatible
 * with the STM32F103 and often sold with its markings (doc/firmware.md,
 * "System clock"). The PLL factors above 16 need a routine in the chip's
 * ROM. Used by the 200 MHz build only.
 */
#ifndef MH2103_H
#define MH2103_H

#include <stdbool.h>
#include <stdint.h>

// Whether this is the variant whose clock routine is known: compares the
// checksum of the boot ROM. Other chips have nothing at the address of the
// routine, and other members of the family may have a different one.
bool mh2103_detect(void);

// Sets the PLL to HSE x `factor` (17 to 32) and the flash to half speed, as
// needed above 106 MHz. Only after mh2103_detect() returned true, on the
// internal oscillator, with the HSE running and the PLL off.
void mh2103_set_pll(uint32_t factor);

#endif
