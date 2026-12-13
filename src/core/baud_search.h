/*
 * Finding the receiver's baud rate.
 *
 * Receivers such as the ATGM336H keep a changed baud rate only in their
 * battery-backed RAM; after some time without power they are back at their
 * default (9600). The firmware then hears nothing at the configured rate.
 *
 * At the rate in use, no valid sentence or UBX frame for NO_DATA_MS starts
 * a search: the other rates are tried for DWELL_MS each, in a fixed order
 * (configured, 9600, 115200, 460800, 38400, 57600, 19200, 230400), until
 * valid data arrive.
 * Data at a rate other than the configured one ends the search with
 * BAUD_FOUND_OTHER: the caller then either tells the receiver to switch to
 * the configured rate (baud_search_restore, at most RESTORE_TRIES times)
 * or keeps the rate it found (baud_search_adopt).
 *
 * Pure logic, no hardware access: the caller switches the UART to the
 * rate baud_search_poll returns.
 */
#ifndef BAUD_SEARCH_H
#define BAUD_SEARCH_H

#include <stdbool.h>
#include <stdint.h>

#define BAUD_SEARCH_NO_DATA_MS    10000u
#define BAUD_SEARCH_DWELL_MS      3000u
#define BAUD_SEARCH_RESTORE_TRIES 3u

typedef enum {
    BAUD_DATA_OK,          // data at the rate in use, nothing to do
    BAUD_DATA_FOUND_OTHER, // search ended at a rate other than the configured one
} baud_data_t;

typedef struct {
    uint32_t configured;     // rate from the settings
    uint32_t current;        // rate the GPS UART runs at
    bool     searching;
    bool     adopted;        // keeping a rate other than the configured one
    uint8_t  index;          // position in the candidate order
    uint8_t  restore_tries;
    uint32_t last_data_ms;   // last valid data, or start of the current wait
    uint32_t last_switch_ms; // last rate change during a search
} baud_search_t;

void baud_search_init(baud_search_t* b, uint32_t configured, uint32_t now_ms);

// Valid sentence or UBX frame received at the current rate
baud_data_t baud_search_data(baud_search_t* b, uint32_t now_ms);

// Returns the rate to switch the GPS UART to, or 0 for no change
uint32_t baud_search_poll(baud_search_t* b, uint32_t now_ms);

// After BAUD_DATA_FOUND_OTHER. Restore: true if another attempt to switch
// the receiver back is allowed; the caller sends the command and switches
// the UART to b->configured (b->current is updated here). Adopt: keep the
// rate found.
bool baud_search_restore(baud_search_t* b, uint32_t now_ms);
void baud_search_adopt(baud_search_t* b);

#endif
