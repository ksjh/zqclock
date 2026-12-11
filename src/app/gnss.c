#include "gnss.h"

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

#define RECONFIGURE_MS   10000u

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
static uint8_t         date_format;
static uint32_t        baud_rate;
static gnss_demux_t    demux;
static uint32_t        last_reconfigure_ms;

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
#define HOST_QUEUE 6
static char          host_queue[HOST_QUEUE][STATUS_SENTENCE_MAX];
static uint8_t       host_queue_head, host_queue_count;
static bool          host_at_line_start = true; // last byte forwarded to the host was '\n'
static host_filter_t host_filter;
static bool          id_query;

void gnss_init(uint32_t baud)
{
    memset(&st, 0, sizeof(st));
    memset(&clock, 0, sizeof(clock));
    baud_rate = baud;
    uart_init(UART_GPS, baud);
    uart_init(UART_HOST, baud);
    last_reconfigure_ms = system_ms();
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

bool gnss_take_id_query(void)
{
    const bool q = id_query;
    id_query     = false;
    return q;
}

static void flush_host_queue(void)
{
    while (host_queue_count > 0 && host_at_line_start) {
        const char*  sentence = host_queue[host_queue_head];
        const size_t len      = strlen(sentence);
        if (uart_tx_free(UART_HOST) < len) {
            return; // whole sentences only; try again later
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
        st.lat_e7 = g->lat_e7;
        st.lon_e7 = g->lon_e7;
        maidenhead_locator(g->lat_e7, g->lon_e7, st.locator);
    } else {
        st.locator[0] = '\0';
    }
    st.altitude_valid = g->altitude_valid;
    st.altitude_dm    = g->altitude_dm;
    if (g->fix_quality > 0) {
        st.last_fix_ms = system_ms();
    }
}

static void detect_model(const char* text)
{
    if (st.model != GNSS_MODEL_UNKNOWN) return;
    if (strstr(text, "AT6558F-5N")) st.model = GNSS_MODEL_ATGM336H;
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

    // Receiver -> parser and host
    while ((n = uart_read(UART_GPS, buf, sizeof(buf))) > 0) {
        uart_write(UART_HOST, buf, n);
        for (size_t i = 0; i < n; i++) {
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
            if (query && status_is_id_query(query)) {
                id_query = true;
            }
        }
    }
    n = host_filter_poll(&host_filter, now_ms, fwd);
    uart_write(UART_GPS, (const uint8_t*)fwd, n);
    uart_poll(UART_GPS);
    uart_poll(UART_HOST);

    // No valid sentence for a while: restart the UARTs at the configured rate
    const uint32_t now  = system_ms();
    configure_ublox(now);
    const uint32_t last = st.last_sentence_ms > last_reconfigure_ms ? st.last_sentence_ms : last_reconfigure_ms;
    if (!pps_only && now - last > RECONFIGURE_MS) {
        uart_init(UART_GPS, baud_rate);
        uart_init(UART_HOST, baud_rate);
        last_reconfigure_ms = now;
    }
}

void gnss_set_baud(uint32_t baud)
{
    // ATGM336H: $PCAS01,n with n = 1..5 for 9600..115200, then save ($PCAS00)
    static const struct {
        uint32_t    baud;
        const char* cmd;
    } atgm[] = {
        { 9600, "$PCAS01,1*1D\r\n" },  { 19200, "$PCAS01,2*1E\r\n" },  { 38400, "$PCAS01,3*1F\r\n" },
        { 57600, "$PCAS01,4*18\r\n" }, { 115200, "$PCAS01,5*19\r\n" },
    };
    if (!listen_only && st.model == GNSS_MODEL_ATGM336H) {
        for (unsigned i = 0; i < sizeof(atgm) / sizeof(atgm[0]); i++) {
            if (atgm[i].baud == baud) {
                uart_write(UART_GPS, (const uint8_t*)atgm[i].cmd, strlen(atgm[i].cmd));
                while (!uart_tx_idle(UART_GPS)) uart_poll(UART_GPS);
                delay_ms(50); // let the module switch before the save command
                uart_set_baud(UART_GPS, baud);
                uart_write(UART_GPS, (const uint8_t*)"$PCAS00*01\r\n", 12);
                while (!uart_tx_idle(UART_GPS)) uart_poll(UART_GPS);
                break;
            }
        }
    }
    baud_rate = baud;
    uart_set_baud(UART_GPS, baud);
    uart_set_baud(UART_HOST, baud);
}
