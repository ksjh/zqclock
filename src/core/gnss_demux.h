/*
 * Splits the receiver's byte stream into NMEA lines and UBX frames, which
 * u-blox receivers interleave on one port. A 0xB5 0x62 sync starts a UBX
 * frame (also inside a broken NMEA line, which is then dropped); anything
 * else is collected as a line up to '\n'. A '$' inside a line starts it
 * again: NMEA text never contains one, so whatever came before was not
 * part of the sentence (e.g. binary data without a line break).
 *
 * CASIC frames (0xBA 0xCE, length U2 little-endian, class, id, payload,
 * 4-byte checksum), which the ATGM336H's AT6558 sends without a line break
 * before the next sentence (binary TIM-TP, on some modules as delivered),
 * are skipped as a whole by their length: the receiver's sentences are
 * not lost behind them, and their payload bytes (which may equal '\n')
 * make no lines. Their content is not used (their TIM-TP has no
 * quantisation error), so the checksum is not checked.
 *
 * gnss_demux_idle() tells whether the stream is between messages, i.e.
 * where sentences of our own may be inserted into the passthrough without
 * splitting a receiver message.
 */
#ifndef GNSS_DEMUX_H
#define GNSS_DEMUX_H

#include "ubx.h"
#include <stdbool.h>
#include <stdint.h>

#define GNSS_LINE_MAX 128
#define CASIC_SYNC1      0xBA
#define CASIC_SYNC2      0xCE
#define CASIC_LENGTH_MAX 512 // a longer length field is taken as noise

typedef enum {
    DEMUX_NONE,
    DEMUX_LINE, // d->line holds a complete line (without CR/LF)
    DEMUX_UBX,  // d->ubx holds a valid frame
} demux_event_t;

typedef struct {
    uint8_t      state;
    char         line[GNSS_LINE_MAX];
    uint16_t     len;
    bool         overflow;
    ubx_parser_t ubx;
    uint32_t     ubx_errors;
    uint16_t     casic_left;   // bytes of the CASIC frame still to skip (or of its length field)
    uint8_t      casic_len_lo;
    uint32_t     casic_frames; // skipped (diagnostics)
} gnss_demux_t;

void          gnss_demux_init(gnss_demux_t* d);
demux_event_t gnss_demux_byte(gnss_demux_t* d, uint8_t c);
bool          gnss_demux_idle(const gnss_demux_t* d);

#endif
