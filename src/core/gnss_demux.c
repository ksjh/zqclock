#include "gnss_demux.h"

enum { IDLE, IN_LINE, SYNC2, IN_UBX, CAS_SYNC2, CAS_LEN_LO, CAS_LEN_HI, IN_CASIC };

void gnss_demux_init(gnss_demux_t* d)
{
    d->state      = IDLE;
    d->len        = 0;
    d->overflow   = false;
    d->ubx_errors = 0;
    d->casic_left   = 0;
    d->casic_frames = 0;
}

bool gnss_demux_idle(const gnss_demux_t* d) { return d->state == IDLE; }

static void start_line(gnss_demux_t* d, uint8_t c)
{
    d->state    = IN_LINE;
    d->len      = 0;
    d->overflow = false;
    if (c != '\r') {
        d->line[d->len++] = (char)c;
    }
}

demux_event_t gnss_demux_byte(gnss_demux_t* d, uint8_t c)
{
    switch (d->state) {
        case IN_UBX:
            switch (ubx_parser_byte(&d->ubx, c)) {
                case UBX_BUSY:
                    return DEMUX_NONE;
                case UBX_FRAME:
                    d->state = IDLE;
                    return DEMUX_UBX;
                default:
                    d->ubx_errors++;
                    d->state = IDLE;
                    return DEMUX_NONE;
            }

        case CAS_SYNC2:
            if (c == CASIC_SYNC2) {
                d->state = CAS_LEN_LO;
                return DEMUX_NONE;
            }
            d->state = IDLE; // lone 0xBA: drop it, treat c as a fresh byte
            return gnss_demux_byte(d, c);

        case CAS_LEN_LO:
            d->casic_len_lo = c;
            d->state        = CAS_LEN_HI;
            return DEMUX_NONE;

        case CAS_LEN_HI: {
            const uint16_t len = (uint16_t)(d->casic_len_lo | (uint16_t)(c << 8));
            if (len > CASIC_LENGTH_MAX) {
                d->state = IDLE; // not a frame: resynchronise on what follows
                return DEMUX_NONE;
            }
            d->casic_left = (uint16_t)(2u + len + 4u); // class, id, payload, checksum
            d->state      = IN_CASIC;
            return DEMUX_NONE;
        }

        case IN_CASIC:
            if (--d->casic_left == 0) {
                d->casic_frames++;
                d->state = IDLE;
            }
            return DEMUX_NONE;

        case SYNC2:
            if (c == UBX_SYNC2) {
                ubx_parser_start(&d->ubx);
                d->state = IN_UBX;
                return DEMUX_NONE;
            }
            d->state = IDLE; // lone 0xB5: drop it, treat c as a fresh byte
            return gnss_demux_byte(d, c);

        case IN_LINE:
            if (c == UBX_SYNC1) {
                d->state = SYNC2; // binary frame interrupts a broken line
                return DEMUX_NONE;
            }
            if (c == CASIC_SYNC1) {
                d->state = CAS_SYNC2;
                return DEMUX_NONE;
            }
            if (c == '$') {
                start_line(d, c); // a sentence starts here, whatever came before
                return DEMUX_NONE;
            }
            if (c == '\n') {
                d->state = IDLE;
                if (d->overflow) {
                    return DEMUX_NONE;
                }
                if (d->len > 0 && d->line[d->len - 1] == '\r') {
                    d->len--;
                }
                d->line[d->len] = '\0';
                return DEMUX_LINE;
            }
            if (d->len < GNSS_LINE_MAX - 1) {
                d->line[d->len++] = (char)c;
            } else {
                d->overflow = true;
            }
            return DEMUX_NONE;

        default: // IDLE
            if (c == UBX_SYNC1) {
                d->state = SYNC2;
            } else if (c == CASIC_SYNC1) {
                d->state = CAS_SYNC2;
            } else if (c != '\n' && c != '\r') {
                start_line(d, c);
            }
            return DEMUX_NONE;
    }
}
