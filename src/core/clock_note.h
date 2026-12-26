/*
 * Memory of clock failures across restarts.
 *
 * If the 10 MHz stops while the MCU runs from it, the firmware restarts
 * once it is back (src/app/main.c). With the factory wiring the signal at
 * OSC_IN can be only just enough for HSE bypass, so the next start prefers
 * the other HSE mode. The note is kept in RAM that the start-up code does
 * not clear: it survives a restart, but not a power cycle, after which
 * bypass is preferred again.
 */
#ifndef CLOCK_NOTE_H
#define CLOCK_NOTE_H

#include <stdbool.h>
#include <stdint.h>

// the count is reported with one digit
#define CLOCK_NOTE_MAX_FAILURES 9u
// A failure within this time after the start is an early one; after this
// many in a row the clock is unusable, and restarting at once is pointless
#define CLOCK_NOTE_EARLY_MS 60000u
#define CLOCK_NOTE_MAX_EARLY 4u

typedef struct {
  uint32_t magic;
  uint8_t failures;       // since power-up, saturating
  uint8_t prefer_crystal; // HSE mode to try first: 0 bypass, 1 crystal
  uint8_t starting;       // the switch to the PLL has begun, not finished
  uint8_t crystal;        // mode of that switch
  uint32_t early;         // early failures in a row
  uint32_t check;         // over the fields above
} clock_note_t;

// At every start: takes the note over, or clears it after power-up
// (`power_on`) or if its content is not valid. A switch to the PLL that did
// not finish (the watchdog ended it) counts as a failure of its mode.
void clock_note_boot(clock_note_t *n, bool power_on);

// The clock failed in this HSE mode, `up_ms` after the start: count, and
// prefer the other one
void clock_note_failed(clock_note_t *n, bool crystal, uint32_t up_ms);

// True after CLOCK_NOTE_MAX_EARLY early failures in a row
bool clock_note_unusable(const clock_note_t *n);

// Around the switch to the PLL
void clock_note_switching(clock_note_t *n, bool crystal);
void clock_note_switched(clock_note_t *n);

#endif
