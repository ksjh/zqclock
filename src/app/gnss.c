#include "gnss.h"

#include "core/baud_search.h"
#include "core/display_clock.h"
#include "core/fmt.h"
#include "core/gnss_demux.h"
#include "core/host_filter.h"
#include "core/locator.h"
#include "core/nmea.h"
#include "core/sats_view.h"
#include "core/settings.h"
#include "core/status_nmea.h"
#include "core/ubx.h"
#include "hw/system.h"
#include "hw/uart.h"

#include <string.h>

// Free space kept in the host TX ring for receiver data: own sentences are
// queued only above it, and a receiver message is only started if it fits
#define HOST_RESERVE 96u

// u-blox probing and TIM-TP configuration (qErr mode auto)
#define PROBE_START_MS     2000u  // after the first sentence: receiver is up
#define PROBE_INTERVAL_MS  3000u
#define PROBE_TRIES        3u
#define ENABLE_INTERVAL_MS 5000u
#define ENABLE_TRIES       3u
#define TIM_TP_LOST_MS     10000u // re-enable after this (receiver reset)
#define HOST_QUIET_MS      500u   // no own commands while a host tool talks

static gnss_status_t   st;
static display_clock_t clock;
static int8_t          utc_offset_h;
static civil_time_t    utc_next;        // UTC at the PPS after the last time sentence (with date)
static uint32_t        utc_next_ms;     // when that sentence was received; 0: none yet
static uint8_t         date_format;
static gnss_demux_t    demux;
static baud_search_t   bsearch;
static bool            forwarding;   // current receiver message goes to the host
static bool            host_cut;     // a message to the host was cut off: end the line first

static qerr_t   qerr;
static sats_view_t sats_view;
static uint8_t  qerr_mode;
static bool     pps_only;
static bool     listen_only;
static uint32_t first_sentence_ms;
static uint8_t  probe_tries;
static uint32_t last_probe_ms;
static uint8_t  enable_tries;
static uint32_t last_enable_ms;
static uint32_t last_host_rx_ms;

// Sentences of our own for the host, inserted between receiver sentences
// Up to 10 own sentences in one second (90..97, or 91..97 with the two
// parts of 99, sent at :30), plus a reply (98) or the answer to a query
// (90, or 99 in two parts)
#define HOST_QUEUE 12
static char          host_queue[HOST_QUEUE][STATUS_SENTENCE_MAX];
static uint8_t       host_queue_head, host_queue_count;
static bool          host_at_line_start = true; // last byte forwarded to the host was '\n'
static host_filter_t host_filter;
// Lines from the host for the application (queries, commands)
#define HOST_LINES 2
static char    host_lines[HOST_LINES][HOST_FILTER_LINE_MAX + 1];
static uint8_t host_lines_head, host_lines_count;

void gnss_init(uint32_t baud)
{
    memset(&st, 0, sizeof(st));
    memset(&clock, 0, sizeof(clock));
    uart_init(UART_GPS, baud);
    uart_init(UART_HOST, baud);
    baud_search_init(&bsearch, baud, system_ms());
    host_filter_init(&host_filter);
    gnss_demux_init(&demux);
    qerr_init(&qerr);
    sats_view_init(&sats_view);
}

void gnss_set_qerr_mode(uint8_t mode) { qerr_mode = mode; }

void gnss_set_pps_only(bool on) { pps_only = on; }

void gnss_set_listen_only(bool on) { listen_only = on; }

qerr_t* gnss_qerr(void) { return &qerr; }

bool gnss_host_send(const char* sentence)
{
    if (host_queue_count == HOST_QUEUE || strlen(sentence) >= STATUS_SENTENCE_MAX) {
        return false;
    }
    strcpy(host_queue[(host_queue_head + host_queue_count) % HOST_QUEUE], sentence);
    host_queue_count++;
    return true;
}

// Bounded string copy (size > 0)
static void copy_line(char* out, size_t size, const char* src)
{
    size_t n = strlen(src);
    if (n >= size) n = size - 1u;
    memcpy(out, src, n);
    out[n] = '\0';
}

bool gnss_take_host_line(char* out, size_t size)
{
    if (host_lines_count == 0) {
        return false;
    }
    copy_line(out, size, host_lines[host_lines_head]);
    host_lines_head = (uint8_t)((host_lines_head + 1u) % HOST_LINES);
    host_lines_count--;
    return true;
}

bool gnss_host_idle(void) { return host_queue_count == 0 && uart_tx_idle(UART_HOST); }

static void flush_host_queue(void)
{
    if (host_queue_count > 0 && host_at_line_start && host_cut && uart_tx_free(UART_HOST) >= 2u + HOST_RESERVE) {
        uart_write(UART_HOST, (const uint8_t*)"\r\n", 2); // end the line that was cut off
        host_cut = false;
    }
    while (host_queue_count > 0 && host_at_line_start && !host_cut) {
        const char*  sentence = host_queue[host_queue_head];
        const size_t len      = strlen(sentence);
        if (uart_tx_free(UART_HOST) < len + HOST_RESERVE) {
            return; // whole sentences only, receiver data first; try again later
        }
        uart_write(UART_HOST, (const uint8_t*)sentence, len);
        host_queue_head = (uint8_t)((host_queue_head + 1u) % HOST_QUEUE);
        host_queue_count--;
    }
}

const gnss_status_t* gnss_status(void) { return &st; }

int gnss_sats_in_view(void) { return sats_view_total(&sats_view, system_ms()); }

void gnss_sats_system(int sys, int* used, int* view)
{
    *used = sats_view_system_used(&sats_view, sys, system_ms());
    *view = sats_view_system_total(&sats_view, sys, system_ms());
}

int gnss_signals(sats_signal_t* out, int max) { return sats_view_signals(&sats_view, system_ms(), out, max); }

int gnss_sats_used(void)
{
    const int n = sats_view_used(&sats_view, system_ms());
    return n >= 0 ? n : st.sats;
}

bool gnss_utc_next_pps(civil_time_t* utc, uint32_t* received_ms)
{
    if (utc_next_ms == 0) {
        return false;
    }
    *utc         = utc_next;
    *received_ms = utc_next_ms;
    return true;
}

bool gnss_has_fix(uint32_t max_age_ms)
{
    return st.last_fix_ms != 0 && system_ms() - st.last_fix_ms <= max_age_ms;
}

void gnss_set_display(int8_t offset_h, uint8_t format)
{
    utc_offset_h = offset_h;
    date_format  = format;
}

const char* gnss_model_name(gnss_model_t m)
{
    switch (m) {
        case GNSS_MODEL_ATGM336H: return "ATGM336H";
        case GNSS_MODEL_NEO6M:    return "NEO-6M";
        case GNSS_MODEL_NEOM9N:   return "NEO-M9N";
        case GNSS_MODEL_UBLOX:    return "u-blox";
        default:                  return "unknown";
    }
}

static void put2(char* dst, unsigned v)
{
    dst[0] = (char)('0' + v / 10u % 10u);
    dst[1] = (char)('0' + v % 10u);
}

// Formats 0..4 as in the original firmware: dd/mm/yy, mm/dd/yy, yy/mm/dd,
// dd.mm.yy, yy-mm-dd (default); 5: yyyymmdd (ISO 8601 basic format)
static void format_date(const civil_time_t* t)
{
    const unsigned yy = (unsigned)(t->year % 100);
    if (date_format == 5) {
        const unsigned y = (unsigned)t->year % 10000u;
        put2(st.date, y / 100u);
        put2(st.date + 2, y % 100u);
        put2(st.date + 4, t->month);
        put2(st.date + 6, t->day);
        st.date[8] = '\0';
        return;
    }
    unsigned       a, b, c;
    char           sep = '/';
    switch (date_format) {
        case 1:  a = t->month; b = t->day;   c = yy;     break;
        case 2:  a = yy;       b = t->month; c = t->day; break;
        case 3:  a = t->day;   b = t->month; c = yy;     sep = '.'; break;
        case 4:  a = yy;       b = t->month; c = t->day; sep = '-'; break;
        default: a = t->day;   b = t->month; c = yy;     break;
    }
    put2(st.date, a);
    st.date[2] = sep;
    put2(st.date + 3, b);
    st.date[5] = sep;
    put2(st.date + 6, c);
    st.date[8] = '\0';
}

static void update_clock(const nmea_time_t* t)
{
    civil_time_t local;
    bool         date_valid;
    if (!display_clock_next_pps(&clock, t, (int32_t)utc_offset_h * 3600, &local, &date_valid)) {
        return;
    }
    // The same in UTC, for time codes (they need the date: day of year)
    civil_time_t utc;
    bool         utc_date_valid;
    if (display_clock_next_pps(&clock, t, 0, &utc, &utc_date_valid) && utc_date_valid) {
        utc_next    = utc;
        utc_next_ms = system_ms() | 1u; // 0 means "none yet"
    }
    put2(st.time, local.hour);
    st.time[2] = ':';
    put2(st.time + 3, local.minute);
    st.time[5] = ':';
    put2(st.time + 6, local.second);
    st.time[8] = '\0';
    if (date_valid) {
        format_date(&local);
    }
}

static void handle_gga(const nmea_gga_t* g)
{
    update_clock(&g->time);
    st.fix_quality = g->fix_quality;
    st.sats        = g->num_sats;
    st.hdop_valid  = g->hdop_valid;
    st.hdop_centi  = g->hdop_centi;
    st.position_valid = g->position_valid;
    if (g->position_valid) {
        st.lat_deg_e7 = g->lat_deg_e7;
        st.lon_deg_e7 = g->lon_deg_e7;
        maidenhead_locator(g->lat_deg_e7, g->lon_deg_e7, st.locator);
    } else {
        st.locator[0] = '\0';
    }
    st.altitude_valid = g->altitude_valid;
    st.altitude_dm    = g->altitude_dm;
    if (g->fix_quality > 0) {
        st.last_fix_ms = system_ms();
    }
}

static void write_gps_blocking(const uint8_t* data, size_t len)
{
    uart_write(UART_GPS, data, len);
    while (!uart_tx_idle(UART_GPS)) uart_poll(UART_GPS);
}

// Tells the receiver, at the rate the GPS UART runs at now, to switch to
// `target`, then switches the GPS UART. ATGM336H: $PCAS01 (and $PCAS00 to
// save, at the new rate); u-blox: CFG-PRT (6/7/8) and CFG-VALSET (9/10),
// RAM layer. With an unknown receiver all of them are sent: each family
// ignores the other's commands.
static void switch_receiver_baud(uint32_t target)
{
    static const struct {
        uint32_t    baud;
        const char* cmd;
    } atgm[] = {
        { 9600, "$PCAS01,1*1D\r\n" },  { 19200, "$PCAS01,2*1E\r\n" },  { 38400, "$PCAS01,3*1F\r\n" },
        { 57600, "$PCAS01,4*18\r\n" }, { 115200, "$PCAS01,5*19\r\n" },
    };
    const bool ublox = st.ubx_seen || st.model == GNSS_MODEL_NEO6M || st.model == GNSS_MODEL_NEOM9N ||
                       st.model == GNSS_MODEL_UBLOX;
    const bool is_atgm = st.model == GNSS_MODEL_ATGM336H;
    bool       save  = false;
    if (is_atgm || !ublox) {
        for (unsigned i = 0; i < sizeof(atgm) / sizeof(atgm[0]); i++) {
            if (atgm[i].baud == target) {
                write_gps_blocking((const uint8_t*)atgm[i].cmd, strlen(atgm[i].cmd));
                save = true;
            }
        }
    }
    if (ublox || !is_atgm) {
        uint8_t frame[32];
        write_gps_blocking(frame, ubx_build_set_baud_prt(frame, sizeof(frame), target));
        write_gps_blocking(frame, ubx_build_set_baud_valset(frame, sizeof(frame), target));
    }
    delay_ms(50); // let the receiver switch
    uart_set_baud(UART_GPS, target);
    if (save) {
        write_gps_blocking((const uint8_t*)"$PCAS00*01\r\n", 12);
    }
}

// A valid sentence or UBX frame at the rate the GPS UART runs at
static void valid_data(void)
{
    const uint32_t now = system_ms();
    if (baud_search_data(&bsearch, now) == BAUD_DATA_FOUND_OTHER) {
        if (!listen_only && baud_search_restore(&bsearch, now)) {
            switch_receiver_baud(bsearch.configured);
            return; // the next valid data show whether it worked
        }
        baud_search_adopt(&bsearch);
    }
    // The host port follows the rate the receiver talks at
    if (!bsearch.searching && uart_baud(UART_HOST) != bsearch.current) {
        uart_set_baud(UART_HOST, bsearch.current);
    }
}

static void detect_model(const char* text)
{
    if (st.model != GNSS_MODEL_UNKNOWN) return;
    if (strstr(text, "AT6558")) st.model = GNSS_MODEL_ATGM336H; // AT6558-5N and AT6558F-5N
    else if (strstr(text, "HW UBX-G")) st.model = GNSS_MODEL_NEO6M;
    else if (strstr(text, "HW UBX 9")) st.model = GNSS_MODEL_NEOM9N;
    else if (strstr(text, "UBX")) st.model = GNSS_MODEL_UBLOX; // other u-blox, e.g. "HW UBX-M80xx"
}

static void parse_line(char* line) // split in place: the demux is done with it
{
    nmea_sentence_t s;
    if (nmea_split(line, &s) != NMEA_OK) {
        st.errors++;
        return;
    }
    st.sentences++;
    st.last_sentence_ms = system_ms();
    valid_data();
    if (first_sentence_ms == 0) {
        first_sentence_ms = st.last_sentence_ms | 1u; // 0 means "none yet"
    }

    nmea_gga_t  gga;
    nmea_rmc_t  rmc;
    const char* text;
    if (nmea_parse_gga(&s, &gga)) {
        handle_gga(&gga);
    } else if (nmea_parse_rmc(&s, &rmc)) {
        display_clock_set_date(&clock, &rmc.date, &rmc.time);
        update_clock(&rmc.time);
    } else if ((text = nmea_txt_text(&s)) != NULL) {
        detect_model(text);
    } else {
        sats_view_update(&sats_view, &s, system_ms());
    }
}

static void handle_ubx(const ubx_parser_t* f)
{
    valid_data();
    st.ubx_seen = true;
    if (st.model == GNSS_MODEL_UNKNOWN) {
        st.model = GNSS_MODEL_UBLOX;
    }
    ubx_tim_tp_t tp;
    if (ubx_decode_tim_tp(f, &tp)) {
        st.tim_tp++;
        st.last_tim_tp_ms = system_ms();
        enable_tries      = 0;
        qerr_on_tim_tp(&qerr, st.last_tim_tp_ms, tp.qerr_ps, tp.qerr_valid);
    } else if (f->cls == UBX_CLASS_MON && f->id == UBX_ID_MON_VER) {
        st.ubx_timing = ubx_mon_ver_is_timing(f);
    }
}

static void send_to_receiver(const uint8_t* frame, size_t len)
{
    if (len > 0 && uart_tx_free(UART_GPS) >= len) {
        uart_write(UART_GPS, frame, len);
    }
}

// Probes for a u-blox receiver and enables TIM-TP on it. Configuration goes
// to the RAM layer only, so a receiver reset loses it: TIM-TP missing for a
// while triggers new attempts.
static void configure_ublox(uint32_t now)
{
    if (pps_only || listen_only || qerr_mode != QERR_MODE_AUTO || first_sentence_ms == 0 || now - first_sentence_ms < PROBE_START_MS ||
        now - last_host_rx_ms < HOST_QUIET_MS) {
        return;
    }
    uint8_t    frame[24];
    const bool ublox = st.ubx_seen || st.model == GNSS_MODEL_NEO6M || st.model == GNSS_MODEL_NEOM9N ||
                       st.model == GNSS_MODEL_UBLOX;
    if (!ublox) {
        if (probe_tries < PROBE_TRIES && now - last_probe_ms >= PROBE_INTERVAL_MS) {
            send_to_receiver(frame, ubx_build_poll_mon_ver(frame, sizeof(frame)));
            probe_tries++;
            last_probe_ms = now;
        }
        return;
    }
    const bool tim_tp_flowing = st.tim_tp > 0 && now - st.last_tim_tp_ms < TIM_TP_LOST_MS;
    if (!tim_tp_flowing && enable_tries < ENABLE_TRIES && now - last_enable_ms >= ENABLE_INTERVAL_MS) {
        // u-blox 6/7/8 understand CFG-MSG, 9/10 CFG-VALSET; the other one is
        // rejected (NAK) or ignored
        send_to_receiver(frame, ubx_build_enable_tim_tp_m8(frame, sizeof(frame)));
        send_to_receiver(frame, ubx_build_enable_tim_tp_valset(frame, sizeof(frame)));
        if (!st.ubx_timing && enable_tries == 0) {
            send_to_receiver(frame, ubx_build_poll_mon_ver(frame, sizeof(frame)));
        }
        enable_tries++;
        last_enable_ms = now;
    }
}

void gnss_poll(void)
{
    uint8_t buf[64];
    size_t  n;

    // Receiver -> parser and host. Passthrough only while both ports run at
    // the same rate (not during a baud search), and per whole message: a
    // message is started only with HOST_RESERVE bytes free, and if the ring
    // fills up anyway, the rest of it is dropped and the line ended before
    // the next one, so the host never sees two messages run together.
    const bool same_rate = uart_baud(UART_GPS) == uart_baud(UART_HOST);
    while ((n = uart_read(UART_GPS, buf, sizeof(buf))) > 0) {
        for (size_t i = 0; i < n; i++) {
            if (gnss_demux_idle(&demux)) { // this byte starts a message (or is noise between them)
                forwarding = same_rate && uart_tx_free(UART_HOST) >= HOST_RESERVE;
                if (forwarding && host_cut) {
                    uart_write(UART_HOST, (const uint8_t*)"\r\n", 2);
                    host_cut = false;
                }
                if (!forwarding && same_rate) {
                    st.host_drops++;
                }
            }
            if (forwarding && uart_write(UART_HOST, &buf[i], 1) == 0) {
                forwarding = false;
                host_cut   = true;
                st.host_drops++;
            }
            switch (gnss_demux_byte(&demux, buf[i])) {
                case DEMUX_LINE: parse_line(demux.line); break;
                case DEMUX_UBX:  handle_ubx(&demux.ubx); break;
                default:         break;
            }
        }
        // Own sentences only between complete NMEA lines and UBX frames
        host_at_line_start = gnss_demux_idle(&demux);
        st.ubx_errors      = demux.ubx_errors;
    }
    flush_host_queue();

    // Host -> receiver (configuration tools), except queries addressed to us
    char           fwd[HOST_FILTER_LINE_MAX + 1];
    const uint32_t now_ms = system_ms();
    while ((n = uart_read(UART_HOST, buf, sizeof(buf))) > 0) {
        last_host_rx_ms = now_ms;
        for (size_t i = 0; i < n; i++) {
            const char*  query;
            const size_t k = host_filter_byte(&host_filter, (char)buf[i], now_ms, fwd, &query);
            uart_write(UART_GPS, (const uint8_t*)fwd, k);
            if (query && host_lines_count < HOST_LINES) { // more in one go: dropped
                copy_line(host_lines[(host_lines_head + host_lines_count) % HOST_LINES], HOST_FILTER_LINE_MAX + 1, query);
                host_lines_count++;
            }
        }
    }
    n = host_filter_poll(&host_filter, now_ms, fwd);
    uart_write(UART_GPS, (const uint8_t*)fwd, n);
    uart_poll(UART_GPS);
    uart_poll(UART_HOST);

    // No valid data for a while: look for the receiver at the other rates
    // (restarting the UART also clears any stuck state)
    const uint32_t now = system_ms();
    configure_ublox(now);
    if (!pps_only) {
        const uint32_t rate = baud_search_poll(&bsearch, now);
        if (rate != 0) {
            uart_init(UART_GPS, rate);
        }
    }
}

uint32_t gnss_baud_actual(void) { return bsearch.current; }

uint8_t gnss_baud_state(void) { return bsearch.searching ? 1u : bsearch.adopted ? 2u : 0u; }

void gnss_set_baud(uint32_t rate)
{
    // Tell the receiver first (it listens at the rate in use), unless it
    // must not be talked to
    if (!listen_only && !pps_only && !bsearch.searching) {
        switch_receiver_baud(rate);
    }
    uart_set_baud(UART_GPS, rate);
    uart_set_baud(UART_HOST, rate);
    baud_search_init(&bsearch, rate, system_ms());
}
