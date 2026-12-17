#ifndef LOCATOR_H
#define LOCATOR_H

#include <stdint.h>

#define MAIDENHEAD_LEN                                                         \
  8 // field, square, subsquare, extended square: "JN59mo12"

// Maidenhead locator for a position in 1e-7 degrees, in integer arithmetic.
// Fields upper case, subsquare lower case. out must hold MAIDENHEAD_LEN + 1
// chars.
void maidenhead_locator(int32_t lat_deg_e7, int32_t lon_deg_e7, char *out);

#endif
