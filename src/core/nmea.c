#include "nmea.h"

#include <stddef.h>
#include <string.h>

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

nmea_status_t nmea_split(char* line, nmea_sentence_t* s)
{
    s->count = 0;
    if (line[0] != '$') {
        return NMEA_ERR_FRAMING;
    }

    // Checksum is the XOR of everything between '$' and '*'
    uint8_t sum = 0;
    char*   p   = line + 1;
    while (*p != '\0' && *p != '*') {
        sum ^= (uint8_t)*p++;
    }
    if (*p != '*') {
        return NMEA_ERR_FRAMING;
    }
    // p[2] is only read if p[1] was a hex digit, i.e. not the terminator
    const int hi = hex_value(p[1]);
    const int lo = (hi < 0) ? -1 : hex_value(p[2]);
    if (lo < 0) {
        return NMEA_ERR_FRAMING;
    }
    for (const char* q = p + 3; *q != '\0'; q++) {
        if (*q != '\r' && *q != '\n') {
            return NMEA_ERR_FRAMING;
        }
    }
    if (sum != (uint8_t)((hi << 4) | lo)) {
        return NMEA_ERR_CHECKSUM;
    }

    *p      = '\0'; // cut off "*hh\r\n"
    char* f = line + 1;
    for (;;) {
        if (s->count == NMEA_MAX_FIELDS) {
            s->count = 0;
            return NMEA_ERR_TOO_MANY_FIELDS;
        }
        s->field[s->count++] = f;
        char* comma          = strchr(f, ',');
        if (comma == NULL) {
            break;
        }
        *comma = '\0';
        f      = comma + 1;
    }
    return NMEA_OK;
}

bool nmea_is_type(const nmea_sentence_t* s, const char* type)
{
    if (s->count == 0) {
        return false;
    }
    // Standard sentences: two-letter talker ID + three-letter type.
    // Proprietary sentences start with 'P' and are excluded.
    const char* id = s->field[0];
    return strlen(id) == 5 && id[0] != 'P' && memcmp(id + 2, type, 3) == 0;
}

bool nmea_parse_fixed(const char* str, unsigned decimals, int32_t* out)
{
    if (decimals > 9) {
        return false;
    }
    bool neg = false;
    if (*str == '-' || *str == '+') {
        neg = (*str == '-');
        str++;
    }
    if (!is_digit(*str)) {
        return false; // also rejects empty fields
    }

    int64_t  v          = 0;
    unsigned int_digits = 0;
    while (is_digit(*str)) {
        if (++int_digits > 9) {
            return false;
        }
        v = v * 10 + (*str++ - '0');
    }
    unsigned frac_digits = 0;
    if (*str == '.') {
        str++;
        while (is_digit(*str)) {
            if (frac_digits < decimals) {
                v = v * 10 + (*str - '0');
                frac_digits++;
            }
            str++;
        }
    }
    if (*str != '\0') {
        return false;
    }
    for (; frac_digits < decimals; frac_digits++) {
        v *= 10;
    }
    if (v > INT32_MAX) {
        return false;
    }
    *out = neg ? -(int32_t)v : (int32_t)v;
    return true;
}

// Unsigned integer without sign or decimals, at most max
static bool parse_uint(const char* str, uint32_t max, uint32_t* out)
{
    if (!is_digit(*str)) {
        return false;
    }
    uint32_t v = 0;
    while (is_digit(*str)) {
        v = v * 10 + (uint32_t)(*str++ - '0');
        if (v > max) {
            return false;
        }
    }
    if (*str != '\0') {
        return false;
    }
    *out = v;
    return true;
}

static bool parse_2digits(const char* p, unsigned* out)
{
    if (!is_digit(p[0]) || !is_digit(p[1])) {
        return false;
    }
    *out = (unsigned)(p[0] - '0') * 10 + (unsigned)(p[1] - '0');
    return true;
}

// "hhmmss" or "hhmmss.sss"; fractional seconds are ignored
static void parse_time(const char* str, nmea_time_t* t)
{
    unsigned h, m, s;
    t->valid = false;
    // Short-circuit evaluation never reads past the terminator
    if (!parse_2digits(str, &h) || !parse_2digits(str + 2, &m) || !parse_2digits(str + 4, &s)) {
        return;
    }
    if ((str[6] != '\0' && str[6] != '.') || h > 23 || m > 59 || s > 60) {
        return;
    }
    t->hour   = (uint8_t)h;
    t->minute = (uint8_t)m;
    t->second = (uint8_t)s;
    t->valid  = true;
}

// "ddmmyy"
static void parse_date(const char* str, nmea_date_t* d)
{
    unsigned day, month, year;
    d->valid = false;
    if (!parse_2digits(str, &day) || !parse_2digits(str + 2, &month) || !parse_2digits(str + 4, &year)) {
        return;
    }
    if (str[6] != '\0' || day < 1 || day > 31 || month < 1 || month > 12) {
        return;
    }
    d->day   = (uint8_t)day;
    d->month = (uint8_t)month;
    d->year  = (uint16_t)(2000 + year);
    d->valid = true;
}

// "ddmm.mmmm" or "dddmm.mmmm" plus hemisphere letter -> 1e-7 degrees
static bool parse_coordinate(const char* str, const char* hemisphere, char positive, char negative,
                             int32_t max_degrees, int32_t* out)
{
    const char*  dot     = strchr(str, '.');
    const size_t int_len = (dot != NULL) ? (size_t)(dot - str) : strlen(str);
    if (int_len < 3 || int_len > 5) {
        return false;
    }

    // Everything before the last two integer digits is degrees
    int32_t degrees = 0;
    for (size_t i = 0; i < int_len - 2; i++) {
        if (!is_digit(str[i])) {
            return false;
        }
        degrees = degrees * 10 + (str[i] - '0');
    }
    int32_t minutes_e7;
    if (!is_digit(str[int_len - 2]) || !nmea_parse_fixed(str + int_len - 2, 7, &minutes_e7)) {
        return false;
    }
    if (degrees > max_degrees || minutes_e7 >= 60 * 10000000) {
        return false;
    }

    // minutes / 60 = degrees, rounded to the nearest 1e-7 degree
    int32_t value = degrees * 10000000 + (minutes_e7 + 30) / 60;
    if (value > max_degrees * 10000000) {
        return false;
    }

    if (hemisphere[0] == '\0' || hemisphere[1] != '\0') {
        return false;
    }
    if (hemisphere[0] == negative) {
        value = -value;
    } else if (hemisphere[0] != positive) {
        return false;
    }
    *out = value;
    return true;
}

static bool parse_position(const char* lat, const char* ns, const char* lon, const char* ew,
                           int32_t* lat_deg_e7, int32_t* lon_deg_e7)
{
    if (parse_coordinate(lat, ns, 'N', 'S', 90, lat_deg_e7) && parse_coordinate(lon, ew, 'E', 'W', 180, lon_deg_e7)) {
        return true;
    }
    *lat_deg_e7 = 0;
    *lon_deg_e7 = 0;
    return false;
}

/*
 * GGA: 0 address, 1 time, 2 lat, 3 N/S, 4 lon, 5 E/W, 6 fix quality,
 *      7 satellites used, 8 HDOP, 9 altitude, 10 'M', 11 geoid separation,
 *      12 'M', 13 DGPS age, 14 DGPS station
 */
bool nmea_parse_gga(const nmea_sentence_t* s, nmea_gga_t* g)
{
    if (!nmea_is_type(s, "GGA") || s->count < 13) {
        return false;
    }
    memset(g, 0, sizeof(*g));
    char* const* f = s->field;

    parse_time(f[1], &g->time);
    g->position_valid = parse_position(f[2], f[3], f[4], f[5], &g->lat_deg_e7, &g->lon_deg_e7);

    uint32_t u;
    g->fix_quality = parse_uint(f[6], 9, &u) ? (uint8_t)u : 0;
    g->num_sats    = parse_uint(f[7], 99, &u) ? (uint8_t)u : 0;

    int32_t hdop;
    g->hdop_valid = nmea_parse_fixed(f[8], 2, &hdop) && hdop >= 0 && hdop <= UINT16_MAX;
    g->hdop_centi = g->hdop_valid ? (uint16_t)hdop : 0;

    g->altitude_valid = nmea_parse_fixed(f[9], 1, &g->altitude_dm);
    g->geoid_valid    = nmea_parse_fixed(f[11], 1, &g->geoid_sep_dm);
    return true;
}

/*
 * RMC: 0 address, 1 time, 2 status A/V, 3 lat, 4 N/S, 5 lon, 6 E/W,
 *      7 speed, 8 course, 9 date, 10 magnetic variation, 11 E/W, [12 mode]
 */
bool nmea_parse_rmc(const nmea_sentence_t* s, nmea_rmc_t* r)
{
    if (!nmea_is_type(s, "RMC") || s->count < 10) {
        return false;
    }
    memset(r, 0, sizeof(*r));
    char* const* f = s->field;

    parse_time(f[1], &r->time);
    r->active         = (strcmp(f[2], "A") == 0);
    r->position_valid = parse_position(f[3], f[4], f[5], f[6], &r->lat_deg_e7, &r->lon_deg_e7);
    parse_date(f[9], &r->date);
    return true;
}

// TXT: 0 address, 1 number of messages, 2 message number, 3 text type, 4 text
const char* nmea_txt_text(const nmea_sentence_t* s)
{
    if (!nmea_is_type(s, "TXT") || s->count < 5) {
        return NULL;
    }
    return s->field[4];
}
