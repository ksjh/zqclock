/*
 * Local time for the display, combined from NMEA time and date.
 *
 * The time of day arrives in GGA and RMC, the date only in RMC. Within a
 * burst GGA comes first, so right after midnight a GGA time is combined with
 * the date of the previous RMC; a time of day earlier than that RMC's means
 * that midnight has passed.
 *
 * The display is refreshed on the PPS edge, while the sentences describing a
 * second arrive after its PPS. The time shown at the next PPS is therefore
 * the received time + 1 s. A leap second (:60) is clamped to :59, so the
 * display shows 00:00:00 twice instead of 23:59:60.
 */
#ifndef DISPLAY_CLOCK_H
#define DISPLAY_CLOCK_H

#include "civil_time.h"
#include "nmea.h"
#include <stdbool.h>

typedef struct {
  nmea_date_t date;  // date of the last RMC with a valid date
  uint32_t date_sod; // that RMC's time of day in seconds
} display_clock_t;

// Feed every RMC (time and date of the same sentence).
void display_clock_set_date(display_clock_t *clock, const nmea_date_t *date,
                            const nmea_time_t *time);

// Local time to display at the next PPS for a received UTC time of day.
// Returns false if the time is invalid. *date_valid tells whether the date
// part of *out is meaningful (false until the first RMC with a date).
bool display_clock_next_pps(const display_clock_t *clock,
                            const nmea_time_t *time, int32_t offset_seconds,
                            civil_time_t *out, bool *date_valid);

#endif
