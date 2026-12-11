/*
 * Status output on the host port as standard NMEA 0183 TXT sentences with
 * talker ID ZQ ("timekeeper, quartz"), so no manufacturer code is needed:
 *
 *   $ZQTXT,01,01,<id>,<text>*hh<CR><LF>
 *
 * Text identifiers:
 *   90  identification, at start-up, every 60 s and on query:
 *       ID=ksjh/zqclock;PROTO=1;FW=<version>;UID=<8 hex digits>
 *   91  every second: S=<state>;X=<time error ns>;F=<frequency ppb>;P=<pwm>;T=<tau s>
 *   92  every second: N=<satellites>;Q=<fix quality>;L=<s locked>;H=<s holdover>;
 *       RF=<reference: G GNSS, P PPS only>;V=<satellites in view, empty if unknown>
 *   93  every 10 s:   O=<PPS outliers>;R=<timebase resyncs>;E=<NMEA errors>;M=<missing PPS s>
 *   94  every 10 s, only once u-blox TIM-TP messages have been received:
 *       QS=<qErr sign in use: 1 phase-qErr, -1 phase+qErr, 0 none>;QE=<last qErr ps>;
 *       QC=<corrected PPS samples>;QA=<pairing alarms>
 *   95  every 10 s, only while the receiver reports GSV or GSA: satellites
 *       used/in view per constellation (up to 99), only reported ones, key
 *       "S" + RINEX letter: SG=<used>/<view>;SR=..;SE=..;SC=..;SJ=..;SI=..
 * States: W wait for GPS, C calibrating, A acquire, T tracking, L locked, H holdover.
 * Values are separated by ';' because ',' is the NMEA field delimiter.
 * A program should interpret 91..93 only after it has seen ID=ksjh/zqclock
 * in a 90 sentence on the same port (91..94); PROTO changes only if keys change
 * meaning (new keys may be added within the same PROTO).
 *
 * Query: "$ttZQQ,TXT*hh" (NMEA query sentence: any talker tt asks listener
 * ZQ for TXT) is answered with the identification.
 */
#ifndef STATUS_NMEA_H
#define STATUS_NMEA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define STATUS_PROTO        1
#define STATUS_TEXT_MAX     61 // NMEA 0183 TXT limit
#define STATUS_SENTENCE_MAX 83 // 82 characters + NUL

#define STATUS_ID_TEXT_ID   90
#define STATUS_MAIN_TEXT_ID 91
#define STATUS_GNSS_TEXT_ID 92
#define STATUS_DIAG_TEXT_ID 93
#define STATUS_QERR_TEXT_ID 94
#define STATUS_SATS_TEXT_ID 95

typedef struct {
    char     state;      // W C A T L H
    int64_t  phase_ps;
    int32_t  freq_ppt;
    uint16_t pwm;
    uint16_t tau_s;
    uint8_t  sats;
    int16_t  sats_view;    // satellites in view (GSV), -1 unknown
    uint8_t  fix_quality;
    uint32_t locked_s;
    uint32_t holdover_s;
    uint32_t outliers;
    uint32_t resyncs;
    uint32_t nmea_errors;
    uint32_t missing_pps;
    char     ref;          // 'G' GNSS, 'P' PPS only
    int8_t   qerr_sign;
    int32_t  qerr_last_ps;
    uint32_t qerr_corrected;
    uint32_t qerr_alarms;
    // Per constellation (GPS, GLONASS, Galileo, BeiDou, QZSS, NavIC):
    // used / in view, -1 if not reported
    int16_t  sys_used[6];
    int16_t  sys_view[6];
    uint32_t second;       // sample counter, +1 per second of the local timescale
} status_report_t;

// Wraps text into a TXT sentence; returns its length, or 0 if the text is
// too long or contains characters NMEA does not allow in a field.
size_t status_sentence(char* out, size_t size, unsigned text_id, const char* text);

size_t status_build_id(char* out, size_t size, const char* firmware, uint32_t uid);
size_t status_build(char* out, size_t size, unsigned text_id, const status_report_t* r);

// True for a valid "$ttZQQ,TXT*hh" line (without CR/LF or with)
bool status_is_id_query(const char* line);

#endif
