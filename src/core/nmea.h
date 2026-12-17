/*
 * NMEA 0183 sentence validation, tokenizing and decoding.
 *
 * Usage: nmea_split() validates framing and checksum of one received line and
 * splits it in place into fields; the nmea_parse_*() functions then decode a
 * split sentence into plain structs. No floating point: angles are in
 * 1e-7 degrees, other decimal quantities in the fixed-point unit noted below.
 */
#ifndef NMEA_H
#define NMEA_H

#include <stdbool.h>
#include <stdint.h>

#define NMEA_MAX_FIELDS 24

typedef struct {
    char*   field[NMEA_MAX_FIELDS]; // field[0] is the address, e.g. "GNGGA"
    uint8_t count;
} nmea_sentence_t;

typedef enum {
    NMEA_OK = 0,
    NMEA_ERR_FRAMING,        // no leading '$', or no valid "*hh" at the end
    NMEA_ERR_CHECKSUM,
    NMEA_ERR_TOO_MANY_FIELDS,
} nmea_status_t;

typedef struct {
    bool    valid;
    uint8_t hour, minute, second; // second can be 60 (leap second)
} nmea_time_t;

typedef struct {
    bool     valid;
    uint8_t  day, month;
    uint16_t year; // 2000 + two-digit year from the sentence
} nmea_date_t;

typedef struct {
    nmea_time_t time;
    bool        position_valid;
    int32_t     lat_deg_e7, lon_deg_e7;   // 1e-7 degrees, south/west negative
    uint8_t     fix_quality;      // 0 = no fix, 1 = GPS, 2 = DGPS, ...
    uint8_t     num_sats;
    bool        hdop_valid;
    uint16_t    hdop_centi;       // HDOP * 100
    bool        altitude_valid;
    int32_t     altitude_dm;      // MSL altitude in decimetres
    bool        geoid_valid;
    int32_t     geoid_sep_dm;     // geoid separation in decimetres
} nmea_gga_t;

typedef struct {
    nmea_time_t time;
    bool        active;           // status 'A' (valid) vs 'V' (warning)
    bool        position_valid;
    int32_t     lat_deg_e7, lon_deg_e7;
    nmea_date_t date;
} nmea_rmc_t;

// Validates "$...*hh[\r][\n]" and splits it into s. Modifies line in place:
// commas and '*' are replaced by NUL. On error, s->count is 0.
nmea_status_t nmea_split(char* line, nmea_sentence_t* s);

// True if the sentence is a standard (non-proprietary) one of the given
// three-letter type, for any talker ID, e.g. nmea_is_type(s, "GGA").
bool nmea_is_type(const nmea_sentence_t* s, const char* type);

// Return false if the sentence is not of the right type or has too few
// fields. Otherwise they return true and set the per-item valid flags, since
// receivers send empty fields while they have no fix.
bool nmea_parse_gga(const nmea_sentence_t* s, nmea_gga_t* out);
bool nmea_parse_rmc(const nmea_sentence_t* s, nmea_rmc_t* out);

// Text of a TXT sentence, or NULL if s is not a TXT sentence.
const char* nmea_txt_text(const nmea_sentence_t* s);

// Parses an optionally signed decimal number into fixed point with the given
// number of decimals (at most 9); surplus decimals are truncated.
// Example: ("-12.345", 2) -> -1234. Exposed for testing.
bool nmea_parse_fixed(const char* str, unsigned decimals, int32_t* out);

#endif
