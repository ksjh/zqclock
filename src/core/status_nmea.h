/*
 * Status output on the host port as standard NMEA 0183 TXT sentences with
 * talker ID ZQ ("timekeeper, quartz"), so no manufacturer code is needed:
 *
 *   $ZQTXT,01,01,<id>,<text>*hh<CR><LF>
 *
 * Text identifiers:
 *   88  every 0.5 s, together with 90, while the firmware refuses to run on
 *       this chip (200 MHz build on a chip that is not supported):
 *       NR=<reason: CHIP>;BC=<system clock of this build, MHz>
 *   90  identification, at start-up, every 60 s and on query:
 *       ID=ksjh/zqclock;PROTO=1;FW=<version>;UID=<8 hex digits>;
 *       CK=<system clock MHz>;HS=<HSE mode: B bypass, X crystal>;
 *       with 88: CK=8 (internal oscillator), HS empty (HSE off)
 *   91  every second: S=<state>;X=<time error ns, 0.1 ns>;
 *       F=<frequency ppb>;P=<pwm>;T=<tau s>;C=<second counter>
 *   92  every second: N=<satellites>;Q=<fix quality>;L=<s locked>;
 *       H=<s holdover>;RF=<reference: G GNSS, P PPS only>;
 *       V=<satellites in view, empty if unknown>;
 *       EL=<EFC limit since the last lock: 1 upper, -1 lower, 0 none>
 *   93  every 10 s: O=<PPS outliers>;R=<timebase resyncs>;
 *       E=<NMEA errors>;M=<missing PPS s>;RC=<cause of the last reset:
 *       P power-on, W watchdog, S software, X reset pin, L low-power,
 *       U unknown>;CF=<10 MHz failures since power-up, 0 to 9>
 *   94  every 10 s, only once u-blox TIM-TP messages have been received:
 *       QS=<qErr sign in use: 1 phase-qErr, -1 phase+qErr, 0 none>;
 *       QE=<last qErr ps>;QC=<corrected PPS samples>;QA=<pairing alarms>
 *   95  every 10 s, only while the receiver reports GSV or GSA: satellites
 *       used/in view per constellation (up to 99), only reported ones, key
 *       "S" + RINEX letter: SG=<used>/<view>;SR=..;SE=..;SC=..;SJ=..;SI=..
 *   96  every 10 s: serial links: B=<GPS baud rate in use>;
 *       BS=<0 configured rate, 1 searching, 2 receiver found at another
 *       rate and kept there>;
 *       HD=<receiver messages dropped or cut off towards the host>;
 *       GO=<GPS RX overflows>;HO=<host RX overflows>
 *   97  every 10 s and on the query $ttZQQ,CAL: calibration:
 *       KS=<V valid, N none, while calibrating the stage: C coarse,
 *       W warm-up gate, F fine>;K=<EFC slope, ppt per PWM step, signed>;
 *       Z=<PWM for nominal frequency>;KT=<EFC settling time s>;
 *       KE=<error of the last failed calibration while there is no
 *       valid one, 0 none>;KN=<failed calibrations since start-up, up to
 *       65535>;
 *       KF=<calibration format, CALIB_FORMAT>;
 *       K, Z and KT are empty unless KS is V
 *   98  reply to a command ($ZQCMD, see host_cmd.h): CMD=<command>;OK=1,
 *       or CMD=<command>;ERR=<reason>,
 *       or CMD=<command>;CONF=<token to confirm with>
 *   99  settings, in two parts ($ZQTXT,02,01,99,... and
 *       $ZQTXT,02,02,99,...), at start-up, every 60 s and after a change
 *       (with the status output on), and on the query $ttZQQ,CFG:
 *       part 1: UO=<UTC offset h>;DF=<date format as in the menu>;
 *               CT=<contrast %>;
 *               PO=<PPS offset ns, one decimal, positive: later>;
 *               PF=<PPS output: 10, 100, 200, 500 (ms) or IRIGH>
 *       part 2: TM=<Tau max s>;GB=<GPS baud rate>;SO=<status output 1/0>;
 *               QM=<qErr AUTO or OFF>;RM=<reference GNSS or PPS>;
 *               GT=<GPS TX AUTO or LISTEN>
 * States: W wait for GPS, C calibrating, A acquire, T tracking, L locked,
 * H holdover, M manual EFC (loop open).
 * Values are separated by ';' because ',' is the NMEA field delimiter.
 * A program should interpret 91..99 only after it has seen ID=ksjh/zqclock
 * in a 90 sentence on the same port; PROTO changes only if keys change
 * meaning (new keys may be added within the same PROTO).
 *
 * Queries: "$ttZQQ,TXT*hh" (NMEA query sentence: any talker tt asks listener
 * ZQ for TXT) is answered with the identification, "$ttZQQ,CFG*hh" with the
 * settings (99), "$ttZQQ,CAL*hh" with the calibration (97), all at once and
 * also with the status output off.
 */
#ifndef STATUS_NMEA_H
#define STATUS_NMEA_H

#include "settings.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define STATUS_PROTO 1
// NMEA 0183 TXT limit
#define STATUS_TEXT_MAX 61
// 82 characters + NUL
#define STATUS_SENTENCE_MAX 83

#define STATUS_REFUSED_TEXT_ID 88
#define STATUS_ID_TEXT_ID 90
#define STATUS_MAIN_TEXT_ID 91
#define STATUS_GNSS_TEXT_ID 92
#define STATUS_DIAG_TEXT_ID 93
#define STATUS_QERR_TEXT_ID 94
#define STATUS_SATS_TEXT_ID 95
#define STATUS_LINK_TEXT_ID 96
#define STATUS_CAL_TEXT_ID 97
#define STATUS_REPLY_TEXT_ID 98
#define STATUS_SETTINGS_TEXT_ID 99

typedef struct {
  char state; // W C A T L H
  int64_t phase_ps;
  int32_t freq_ppt;
  uint16_t pwm;
  uint16_t tau_s;
  uint8_t sats;
  int16_t sats_view; // satellites in view (GSV), -1 unknown
  uint8_t fix_quality;
  uint32_t locked_s;
  uint32_t holdover_s;
  uint32_t outliers;
  uint32_t resyncs;
  uint32_t nmea_errors;
  uint32_t missing_pps;
  char ref; // 'G' GNSS, 'P' PPS only
  int8_t qerr_sign;
  int32_t qerr_last_ps;
  uint32_t qerr_corrected;
  uint32_t qerr_alarms;
  // Per constellation (GPS, GLONASS, Galileo, BeiDou, QZSS, NavIC):
  // used / in view, -1 if not reported
  int16_t sys_used[6];
  int16_t sys_view[6];
  uint32_t second;  // sample counter, +1 per second of the local timescale
  int8_t efc_limit; // -1, 0, +1
  uint32_t gps_baud;
  uint8_t baud_state; // 0 configured, 1 searching, 2 other rate kept
  uint32_t host_drops;
  uint32_t gps_rx_overflows;
  uint32_t host_rx_overflows;
  // Calibration (sentence 97)
  char cal_state;   // 'V' valid, 'N' none, or the stage while calibrating: 'C',
                    // 'W', 'F'
  int32_t k_ppt_e3; // EFC slope, 1e-15 per PWM step (only with 'V')
  uint16_t pwm0;    // PWM for nominal frequency (only with 'V')
  uint16_t cal_settle_s; // EFC settling time (only with 'V')
  uint8_t cal_error;     // calib_error_t of the last failed calibration
                         // while there is no valid one
  uint16_t cal_failures; // failed calibrations since start-up
  char reset_cause;      // 'P', 'W', 'S', 'X', 'L' or 'U' (sentence 93)
  // 10 MHz failures since power-up, reported up to 9 (sentence 93)
  uint8_t clock_failures;
} status_report_t;

// Wraps text into a TXT sentence; returns its length, or 0 if the text is
// too long or contains characters NMEA does not allow in a field.
size_t status_sentence(char *out, size_t size, unsigned text_id,
                       const char *text);
// The same as part `part` of `total` (TXT multi-sentence message)
size_t status_sentence_part(char *out, size_t size, unsigned total,
                            unsigned part, unsigned text_id, const char *text);

// `clock_mhz`: the system clock in use; `hse_mode`: 'B' bypass, 'X' crystal
// mode (through the Bluepill's 8 MHz crystal), 0 if the HSE is off
size_t status_build_id(char *out, size_t size, const char *firmware,
                       uint32_t uid, int clock_mhz, char hse_mode);
// 88: this build does not run on this chip
size_t status_build_refused(char *out, size_t size);
size_t status_build(char *out, size_t size, unsigned text_id,
                    const status_report_t *r);

// Reply to a command: CMD=<word>;<key>=<value>, key OK, ERR or CONF
size_t status_build_reply(char *out, size_t size, const char *word,
                          const char *key, const char *value);
// Settings sentence 99, part 1 or 2 (of 2)
size_t status_build_settings(char *out, size_t size, unsigned part,
                             const settings_t *s);

// Query lines "$ttZQQ,<formatter>*hh" (without CR/LF or with): 'T' for
// TXT (identification), 'C' for CFG (settings), 'K' for CAL (calibration),
// 0 for anything else
char status_query(const char *line);
// True for a valid "$ttZQQ,TXT*hh" line
bool status_is_id_query(const char *line);

#endif
