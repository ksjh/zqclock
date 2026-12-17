#include "fmt.h"

#include <stdio.h>
#include <string.h>

static uint32_t abs_u32(int32_t v) { return v < 0 ? 0u - (uint32_t)v : (uint32_t)v; }

int fmt_fixed(char* buf, size_t size, int32_t value, unsigned decimals)
{
    const char*    sign = value < 0 ? "-" : "";
    const uint32_t a    = abs_u32(value);
    if (decimals == 0) {
        return snprintf(buf, size, "%s%lu", sign, (unsigned long)a);
    }
    uint32_t scale = 1;
    for (unsigned i = 0; i < decimals; i++) {
        scale *= 10;
    }
    return snprintf(buf, size, "%s%lu.%0*lu", sign, (unsigned long)(a / scale), (int)decimals,
                    (unsigned long)(a % scale));
}

void fmt_deg_min(char* buf, size_t size, int32_t coord_deg_e7)
{
    const uint32_t a       = abs_u32(coord_deg_e7);
    const uint32_t degrees = a / 10000000;
    // Fraction of a degree (< 1e7) * 60 fits in 32 bits. Rounded to 1e-5
    // minutes; the maximum (9999999 * 60 + 50) / 100 = 5999999 never reaches 60'.
    const uint32_t minutes_e5 = ((a % 10000000) * 60 + 50) / 100;
    char tmp[32]; // generous: the compiler cannot see that degrees <= 180
    snprintf(tmp, sizeof(tmp), "%lu%02lu.%05lu", (unsigned long)degrees, (unsigned long)(minutes_e5 / 100000),
             (unsigned long)(minutes_e5 % 100000));
    if (size > 0) {
        strncpy(buf, tmp, size - 1);
        buf[size - 1] = '\0';
    }
}
