/*
 * GNSS receiver handling: NMEA reception and parsing, passthrough between
 * the receiver (USART3) and the host port (USART2), receiver detection and
 * baud rate commands, display strings for time and date.
 */
#ifndef GNSS_H
#define GNSS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/civil_time.h"
#include "core/qerr.h"
#include "core/sats_view.h"

typedef enum { GNSS_MODEL_UNKNOWN, GNSS_MODEL_ATGM336H, GNSS_MODEL_NEO6M, GNSS_MODEL_NEOM9N, GNSS_MODEL_UBLOX } gnss_model_t;

typedef struct {
    uint8_t      fix_quality;  // from GGA, 0 = no fix
    uint8_t      sats;
    bool         hdop_valid;
    uint16_t     hdop_centi;
    bool         position_valid;
    int32_t      lat_deg_e7, lon_deg_e7;
    bool         altitude_valid;
    int32_t      altitude_dm;
    char         time[9];      // local time to show at the next PPS, "hh:mm:ss"
    char         date[9];      // in the configured format, empty until known
    char         locator[9];
    uint32_t     last_sentence_ms; // last valid sentence
    uint32_t     last_fix_ms;      // last GGA with a fix
    uint32_t     sentences;
    uint32_t     errors;           // framing/checksum errors
    gnss_model_t model;
    // u-blox binary protocol
    bool         ubx_seen;      // any valid UBX frame received
    bool         ubx_timing;    // MON-VER names timing firmware (FWVER=TIM)
    uint32_t     tim_tp;        // TIM-TP messages received
    uint32_t     last_tim_tp_ms;
    uint32_t     ubx_errors;    // UBX checksum errors
    uint32_t     host_drops;    // receiver messages dropped or cut off on the way to the host (port full)
} gnss_status_t;

void                 gnss_init(uint32_t baud);
void                 gnss_poll(void);
const gnss_status_t* gnss_status(void);
bool                 gnss_has_fix(uint32_t max_age_ms);
// UTC at the PPS following the last received time sentence (GGA/RMC, once
// a date is known), and when that sentence arrived (system_ms). False until
// then.
bool                 gnss_utc_next_pps(civil_time_t* utc, uint32_t* received_ms);
// Satellites in view over all constellations and signals (GSV); -1 if not
// reported. Satellites used: from GSA if reported (no cap at 12), else the
// GGA count.
int                  gnss_sats_in_view(void);
int                  gnss_sats_used(void);
// Per constellation (SATS_GPS .. SATS_NAVIC): used / in view, -1 unknown
void                 gnss_sats_system(int sys, int* used, int* view);
// Signal sets currently reported (sorted); returns the count
int                  gnss_signals(sats_signal_t* out, int max);
void                 gnss_set_display(int8_t utc_offset_h, uint8_t date_format);
// New configured rate: tells the receiver to switch (ATGM336H and u-blox
// commands; not in listen-only or PPS-only mode), then changes both UARTs
void                 gnss_set_baud(uint32_t baud);
// Rate the GPS UART runs at: the configured one, a search candidate, or the
// rate the receiver was found at if it could not be switched back
uint32_t             gnss_baud_actual(void);
// 0 at the configured rate, 1 searching, 2 receiver kept at another rate
uint8_t              gnss_baud_state(void);
const char*          gnss_model_name(gnss_model_t m);

// Queues a complete sentence for the host port. It is sent at the next
// line boundary of the passthrough, never inside a receiver sentence.
// Returns false if the queue is full.
bool gnss_host_send(const char* sentence);
// A line from the host addressed to this firmware ($ttZQQ query or $ZQCMD
// command, see core/host_filter.h); false if none is pending
bool gnss_take_host_line(char* out, size_t size);
// All own sentences sent and the host UART idle
bool gnss_host_idle(void);

// u-blox TIM-TP handling. With auto the receiver is probed (MON-VER) and
// TIM-TP output is enabled on u-blox receivers; TIM-TP data always go to
// the qErr corrector, which the caller applies to the PPS phase.
void    gnss_set_qerr_mode(uint8_t mode);

// Pure PPSDO operation (no receiver on the GPS port): no u-blox probing and
// no periodic UART restarts for lack of sentences.
void gnss_set_pps_only(bool pps_only);

// Listen only: the firmware sends nothing to the receiver on its own (no
// probing, no TIM-TP enabling, no baud commands), for receivers whose RX
// line is not connected, e.g. behind a serial splitter. TIM-TP messages
// are still used if the receiver sends them (configured elsewhere). Host
// passthrough to the receiver is unaffected.
void gnss_set_listen_only(bool listen_only);
qerr_t* gnss_qerr(void);

#endif
