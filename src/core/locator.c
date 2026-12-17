#include "locator.h"

/*
 * Grid sizes (lon x lat): field 20 x 10 deg, square 2 x 1 deg,
 * subsquare 5' x 2.5' (1/12 x 1/24 deg), extended square 1/10 of a subsquare.
 * All arithmetic is on non-negative 1e-7 degree values; the subsquare step
 * multiplies the remainder by 12 (24) so that one subsquare spans 1e7 units.
 */
void maidenhead_locator(int32_t lat_deg_e7, int32_t lon_deg_e7, char* out)
{
    // Shift to [0, 360) and [0, 180); the +180/+90 edges belong to the last cell
    int64_t lon = (int64_t)lon_deg_e7 + 1800000000;
    int64_t lat = (int64_t)lat_deg_e7 + 900000000;
    if (lon < 0) lon = 0;
    if (lon > 3599999999) lon = 3599999999;
    if (lat < 0) lat = 0;
    if (lat > 1799999999) lat = 1799999999;

    out[0] = (char)('A' + lon / 200000000);
    out[1] = (char)('A' + lat / 100000000);
    lon %= 200000000;
    lat %= 100000000;

    out[2] = (char)('0' + lon / 20000000);
    out[3] = (char)('0' + lat / 10000000);
    lon = lon % 20000000 * 12;
    lat = lat % 10000000 * 24;

    out[4] = (char)('a' + lon / 10000000);
    out[5] = (char)('a' + lat / 10000000);
    lon %= 10000000;
    lat %= 10000000;

    out[6] = (char)('0' + lon / 1000000);
    out[7] = (char)('0' + lat / 1000000);
    out[8] = '\0';
}
