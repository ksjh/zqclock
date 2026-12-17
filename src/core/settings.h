/*
 * Persistent settings as CRC-protected records in two flash pages.
 *
 * Records are appended to the current page; the valid record with the
 * highest sequence number wins. When the current page is full, the other
 * page is erased and written. A power failure during a write therefore
 * loses at most that write: the half-written record fails its CRC and the
 * previous one is used. With 1 KB pages and 48-byte records one erase
 * happens every 21 writes (the record size is checked in test_settings).
 *
 * This module only decides what to write where; the flash driver does the
 * erasing and programming (STM32F1: half-words, 0xFFFF when erased).
 */
#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SETTINGS_VERSION                                                       \
  7 // 5: EFC open-drain (0..5 V), older calibrations no longer apply; 6:
    // pps_format; 7: PPS offset in ps (0.1 ns steps); version 6 records are
    // converted

// PPS output offset: steps of 0.1 ns, up to +-99999.9 ns
#define SETTINGS_PPS_OFFSET_STEP_PS 100
#define SETTINGS_PPS_OFFSET_MAX_PS 99999900

enum { QERR_MODE_AUTO = 0, QERR_MODE_OFF = 1 };
enum { REF_GNSS = 0, REF_PPS = 1 };
enum { GNSS_TX_AUTO = 0, GNSS_TX_OFF = 1 };
// PPS output format; the codes are stored, so they keep their meaning (the
// menu shows them in another order)
enum {
  PPS_FORMAT_100MS = 0,  // default
  PPS_FORMAT_IRIG_H = 1, // IRIG-H time code (falls back to 100 ms pulses)
  PPS_FORMAT_10MS = 2,
  PPS_FORMAT_200MS = 3,
  PPS_FORMAT_500MS = 4,
};

typedef struct {
  // Calibration result
  int32_t k_ppt_e3;
  uint16_t pwm0;
  uint16_t cal_settle_s;
  uint8_t cal_valid;
  // User settings
  int8_t utc_offset_h;   // -14 .. +14
  uint8_t date_format;   // see ui
  uint8_t contrast;      // 0 .. 100 %
  int32_t pps_offset_ps; // output edge shift, positive: later (multiple of
                         // SETTINGS_PPS_OFFSET_STEP_PS)
  uint32_t gps_baud;
  uint16_t tau_max_s;    // final PLL time constant
  uint8_t status_output; // ZQTXT status sentences on the host port (0/1)
  uint8_t
      qerr_mode; // u-blox TIM-TP qErr: 0 auto (configure, detect sign), 1 off
  uint8_t ref_mode; // reference: REF_GNSS (PPS valid with a fix) or REF_PPS
                    // (PPS only)
  uint8_t gnss_tx; // own commands to the receiver: GNSS_TX_AUTO, or GNSS_TX_OFF
                   // (listen only)
  uint8_t pps_format; // PPS output: PPS_FORMAT_* (pulse width or IRIG-H)
} settings_t;

#define SETTINGS_HEADER_SIZE 16u // magic, sequence, version, length
#define SETTINGS_RECORD_SIZE                                                   \
  ((SETTINGS_HEADER_SIZE + sizeof(settings_t) + 4u + 3u) & ~3u)

void settings_defaults(settings_t *s);

// Width of the plain PPS pulse for a PPS_FORMAT_* value, in ms (IRIG-H:
// 100, its width outside the time code)
uint16_t settings_pps_width_ms(uint8_t pps_format);

// Date format as shown in the menu ("dd/mm/yy", ..., "yyyymmdd")
const char *settings_date_name(uint8_t date_format);

// The values the menu offers for Tau max and the GPS baud rate
extern const uint16_t settings_tau_values[7];
extern const uint32_t settings_baud_values[7];

// Sets one user setting from its text as status sentence 99 reports it
// (key and value, e.g. "TM", "600" or "PF", "IRIGH"; see status_nmea.h).
// Only values the menu offers are accepted. On an error *s is unchanged.
typedef enum {
  SETTINGS_SET_OK,
  SETTINGS_SET_KEY,
  SETTINGS_SET_VALUE
} settings_set_t;
settings_set_t settings_set(settings_t *s, const char *key, const char *value);

// Same user settings (calibration fields not compared)
bool settings_user_equal(const settings_t *a, const settings_t *b);

// Clamps out-of-range values to defaults; returns true if anything changed
bool settings_sanitize(settings_t *s);

typedef struct {
  bool found;        // a valid record exists
  uint8_t page;      // page of the latest valid record
  uint32_t offset;   // its offset within the page
  uint32_t sequence; // its sequence number
} settings_loc_t;

// Scans both pages and loads the latest valid record into *out (defaults
// if there is none).
settings_loc_t settings_load(const uint8_t *const pages[2], uint32_t page_size,
                             settings_t *out);

typedef struct {
  uint8_t page;
  uint32_t offset;
  bool erase_first; // erase the page before programming
  uint32_t sequence;
} settings_write_t;

// Where the next record goes, given the state found by settings_load
settings_write_t settings_plan_write(const uint8_t *const pages[2],
                                     uint32_t page_size,
                                     const settings_loc_t *loc);

// Serialises a record (SETTINGS_RECORD_SIZE bytes)
void settings_encode(const settings_t *s, uint32_t sequence, uint8_t *out);

uint32_t settings_crc32(const uint8_t *data, size_t len);

#endif
