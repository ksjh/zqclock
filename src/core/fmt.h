/*
 * Formatting of fixed-point values for the display, without floating point.
 */
#ifndef FMT_H
#define FMT_H

#include <stddef.h>
#include <stdint.h>

// value / 10^decimals with exactly `decimals` digits after the point and
// correct sign for values between -1 and 0: (-5, 1) -> "-0.5".
// Returns the snprintf result.
int fmt_fixed(char *buf, size_t size, int32_t value, unsigned decimals);

// Absolute value of a 1e-7 degree coordinate as NMEA-style degrees and
// minutes without leading zeros, "4935.12345" for 49 deg 35.12345', cut to
// fit size (the hemisphere is shown separately).
void fmt_deg_min(char *buf, size_t size, int32_t coord_deg_e7);

#endif
