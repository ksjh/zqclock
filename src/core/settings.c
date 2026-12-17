#include "settings.h"

#include "units.h"

#include <string.h>

#define MAGIC 0x4F445347u // "GSDO" little endian

void settings_defaults(settings_t* s)
{
    memset(s, 0, sizeof(*s));
    s->cal_valid     = 0;
    s->pwm0          = 32768;
    s->utc_offset_h  = 0;
    s->date_format   = 4; // yy-mm-dd: year first, unlike any national format
    s->contrast      = 80;
    s->pps_offset_ps = 0;
    s->gps_baud      = 9600;
    s->tau_max_s     = 300;
    s->status_output = 1;
    s->qerr_mode     = QERR_MODE_AUTO;
    s->ref_mode      = REF_GNSS;
    s->gnss_tx       = GNSS_TX_AUTO;
    s->pps_format    = PPS_FORMAT_100MS;
}

const char* settings_date_name(uint8_t date_format)
{
    static const char* const names[6] = { "dd/mm/yy", "mm/dd/yy", "yy/mm/dd", "dd.mm.yy", "yy-mm-dd", "yyyymmdd" };
    return names[date_format % 6u];
}

uint16_t settings_pps_width_ms(uint8_t pps_format)
{
    switch (pps_format) {
        case PPS_FORMAT_10MS:  return 10;
        case PPS_FORMAT_200MS: return 200;
        case PPS_FORMAT_500MS: return 500;
        default:               return 100; // 100 ms, and IRIG-H outside the code
    }
}

const uint16_t settings_tau_values[7]  = { 60, 120, 300, 600, 1200, 2400, 3600 };
const uint32_t settings_baud_values[7] = { 9600, 19200, 38400, 57600, 115200, 230400, 460800 };
#define BAUD_COUNT (sizeof(settings_baud_values) / sizeof(settings_baud_values[0]))

// Whole text as a decimal number with optional sign, in [lo, hi]
static bool text_int(const char* t, int32_t lo, int32_t hi, int32_t* v)
{
    const bool neg = *t == '-';
    if (*t == '-' || *t == '+') t++;
    if (!*t || strlen(t) > 7) return false;
    int32_t x = 0;
    for (; *t; t++) {
        if (*t < '0' || *t > '9') return false;
        x = x * 10 + (*t - '0'); // at most 7 digits: no overflow
    }
    if (neg) x = -x;
    if (x < lo || x > hi) return false;
    *v = x;
    return true;
}

// Index of `t` among `n` names, or -1
static int text_index(const char* t, const char* const* names, int n)
{
    for (int i = 0; i < n; i++) {
        if (strcmp(t, names[i]) == 0) return i;
    }
    return -1;
}

settings_set_t settings_set(settings_t* s, const char* key, const char* value)
{
    static const char* const keys[] = { "UO", "DF", "CT", "PO", "PF", "TM", "GB", "SO", "QM", "RM", "GT" };
    const int                k      = text_index(key, keys, (int)(sizeof(keys) / sizeof(keys[0])));
    if (k < 0) return SETTINGS_SET_KEY;
    int32_t v = 0;
    switch (k) {
        case 0: // UO: UTC offset h
            if (!text_int(value, -14, 14, &v)) return SETTINGS_SET_VALUE;
            s->utc_offset_h = (int8_t)v;
            break;
        case 1: { // DF: date format by name
            int i = 0;
            while (i < 6 && strcmp(value, settings_date_name((uint8_t)i)) != 0) i++;
            if (i == 6) return SETTINGS_SET_VALUE;
            s->date_format = (uint8_t)i;
            break;
        }
        case 2: // CT: contrast %
            if (!text_int(value, 0, 100, &v)) return SETTINGS_SET_VALUE;
            s->contrast = (uint8_t)v;
            break;
        case 3: { // PO: PPS offset ns with up to one decimal, e.g. "-452.6"
            const char* dot = strchr(value, '.');
            char        whole[10];
            int32_t     tenth = 0;
            if (dot) {
                if ((size_t)(dot - value) >= sizeof(whole) || dot[1] < '0' || dot[1] > '9' || dot[2]) {
                    return SETTINGS_SET_VALUE;
                }
                memcpy(whole, value, (size_t)(dot - value));
                whole[dot - value] = '\0';
                tenth              = dot[1] - '0';
            } else if (strlen(value) >= sizeof(whole)) {
                return SETTINGS_SET_VALUE;
            } else {
                strcpy(whole, value);
            }
            // whole may be "-0" for -0.5
            if (!text_int(whole, -99999, 99999, &v)) return SETTINGS_SET_VALUE;
            const bool    neg = whole[0] == '-';
            const int32_t ps  = (neg ? -1 : 1) * ((neg ? -v : v) * PS_PER_NS + tenth * SETTINGS_PPS_OFFSET_STEP_PS);
            if (ps > SETTINGS_PPS_OFFSET_MAX_PS || ps < -SETTINGS_PPS_OFFSET_MAX_PS) return SETTINGS_SET_VALUE;
            s->pps_offset_ps = ps;
            break;
        }
        case 4: { // PF: pulse width in ms or IRIGH
            static const char* const names[] = { "100", "IRIGH", "10", "200", "500" }; // by PPS_FORMAT_* code
            const int                i       = text_index(value, names, 5);
            if (i < 0) return SETTINGS_SET_VALUE;
            s->pps_format = (uint8_t)i;
            break;
        }
        case 5: { // TM: Tau max s, a menu value
            int i = 0;
            while (i < 7 && !(text_int(value, 0, 9999, &v) && v == settings_tau_values[i])) i++;
            if (i == 7) return SETTINGS_SET_VALUE;
            s->tau_max_s = settings_tau_values[i];
            break;
        }
        case 6: { // GB: GPS baud, a menu value
            int i = 0;
            while (i < (int)BAUD_COUNT && !(text_int(value, 0, 999999, &v) && (uint32_t)v == settings_baud_values[i])) i++;
            if (i == (int)BAUD_COUNT) return SETTINGS_SET_VALUE;
            s->gps_baud = settings_baud_values[i];
            break;
        }
        case 7: { // SO: status output
            static const char* const names[] = { "0", "1" };
            const int                i       = text_index(value, names, 2);
            if (i < 0) return SETTINGS_SET_VALUE;
            s->status_output = (uint8_t)i;
            break;
        }
        case 8: { // QM: qErr mode, by QERR_MODE_* code
            static const char* const names[] = { "AUTO", "OFF" };
            const int                i       = text_index(value, names, 2);
            if (i < 0) return SETTINGS_SET_VALUE;
            s->qerr_mode = (uint8_t)i;
            break;
        }
        case 9: { // RM: reference, by REF_* code
            static const char* const names[] = { "GNSS", "PPS" };
            const int                i       = text_index(value, names, 2);
            if (i < 0) return SETTINGS_SET_VALUE;
            s->ref_mode = (uint8_t)i;
            break;
        }
        default: { // GT: own commands to the receiver, by GNSS_TX_* code
            static const char* const names[] = { "AUTO", "LISTEN" };
            const int                i       = text_index(value, names, 2);
            if (i < 0) return SETTINGS_SET_VALUE;
            s->gnss_tx = (uint8_t)i;
            break;
        }
    }
    return SETTINGS_SET_OK;
}

bool settings_user_equal(const settings_t* a, const settings_t* b)
{
    return a->utc_offset_h == b->utc_offset_h && a->date_format == b->date_format && a->contrast == b->contrast
           && a->pps_offset_ps == b->pps_offset_ps && a->gps_baud == b->gps_baud && a->tau_max_s == b->tau_max_s
           && a->status_output == b->status_output && a->qerr_mode == b->qerr_mode && a->ref_mode == b->ref_mode
           && a->gnss_tx == b->gnss_tx && a->pps_format == b->pps_format;
}

bool settings_sanitize(settings_t* s)
{
    settings_t d;
    settings_defaults(&d);
    bool changed = false;
#define FIX(cond, field)        \
    if (!(cond)) {              \
        s->field = d.field;     \
        changed  = true;        \
    }
    FIX(s->utc_offset_h >= -14 && s->utc_offset_h <= 14, utc_offset_h);
    FIX(s->date_format <= 5, date_format);
    FIX(s->contrast <= 100, contrast);
    FIX(s->pps_offset_ps >= -SETTINGS_PPS_OFFSET_MAX_PS && s->pps_offset_ps <= SETTINGS_PPS_OFFSET_MAX_PS
            && s->pps_offset_ps % SETTINGS_PPS_OFFSET_STEP_PS == 0,
        pps_offset_ps);
    bool baud_ok = false;
    for (unsigned b = 0; b < BAUD_COUNT; b++) baud_ok = baud_ok || s->gps_baud == settings_baud_values[b];
    FIX(baud_ok, gps_baud);
    FIX(s->tau_max_s >= 60 && s->tau_max_s <= 4000, tau_max_s);
    FIX(s->status_output <= 1, status_output);
    FIX(s->qerr_mode <= QERR_MODE_OFF, qerr_mode);
    FIX(s->ref_mode <= REF_PPS, ref_mode);
    FIX(s->gnss_tx <= GNSS_TX_OFF, gnss_tx);
    FIX(s->pps_format <= PPS_FORMAT_500MS, pps_format);
    if (s->cal_valid && s->k_ppt_e3 == 0) {
        s->cal_valid = 0;
        changed      = true;
    }
#undef FIX
    return changed;
}

uint32_t settings_crc32(const uint8_t* data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static void put32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/*
 * Layout: magic(4) sequence(4) version(2) length(2) reserved(4) payload crc(4),
 * padded to SETTINGS_RECORD_SIZE with 0xFF. The CRC covers header and payload.
 * The payload is the struct image; both ends are the same firmware build.
 */
void settings_encode(const settings_t* s, uint32_t sequence, uint8_t* out)
{
    memset(out, 0xFF, SETTINGS_RECORD_SIZE);
    put32(out, MAGIC);
    put32(out + 4, sequence);
    out[8]  = (uint8_t)SETTINGS_VERSION;
    out[9]  = (uint8_t)(SETTINGS_VERSION >> 8);
    out[10] = (uint8_t)sizeof(settings_t);
    out[11] = (uint8_t)(sizeof(settings_t) >> 8);
    put32(out + 12, 0);
    memcpy(out + SETTINGS_HEADER_SIZE, s, sizeof(settings_t));
    const size_t crc_at = SETTINGS_HEADER_SIZE + sizeof(settings_t);
    put32(out + crc_at, settings_crc32(out, crc_at));
}

static unsigned record_version(const uint8_t* r) { return r[8] | (unsigned)(r[9] << 8); }

static bool record_valid(const uint8_t* r)
{
    if (get32(r) != MAGIC) return false;
    const unsigned version = record_version(r);
    const unsigned length  = r[10] | (unsigned)(r[11] << 8);
    // Version 6 has the same layout, only the PPS offset was in ns
    if ((version != SETTINGS_VERSION && version != 6u) || length != sizeof(settings_t)) return false;
    const size_t crc_at = SETTINGS_HEADER_SIZE + sizeof(settings_t);
    return get32(r + crc_at) == settings_crc32(r, crc_at);
}

static bool slot_erased(const uint8_t* r)
{
    for (uint32_t i = 0; i < SETTINGS_RECORD_SIZE; i++) {
        if (r[i] != 0xFF) return false;
    }
    return true;
}

settings_loc_t settings_load(const uint8_t* const pages[2], uint32_t page_size, settings_t* out)
{
    settings_loc_t loc = { false, 0, 0, 0 };
    const uint32_t slots = page_size / SETTINGS_RECORD_SIZE;
    for (uint8_t p = 0; p < 2; p++) {
        for (uint32_t i = 0; i < slots; i++) {
            const uint8_t* r = pages[p] + i * SETTINGS_RECORD_SIZE;
            if (slot_erased(r)) {
                break; // records are appended, nothing follows
            }
            if (!record_valid(r)) {
                continue; // interrupted write: skip
            }
            const uint32_t seq = get32(r + 4);
            // Wrap-safe "newer than"
            if (!loc.found || (int32_t)(seq - loc.sequence) > 0) {
                loc.found    = true;
                loc.page     = p;
                loc.offset   = i * SETTINGS_RECORD_SIZE;
                loc.sequence = seq;
            }
        }
    }
    if (loc.found) {
        const uint8_t* r = pages[loc.page] + loc.offset;
        memcpy(out, r + SETTINGS_HEADER_SIZE, sizeof(settings_t));
        if (record_version(r) == 6u) {
            // ns -> ps; the old range was +-999999 ns, beyond the new one sanitize resets it
            const int32_t ns = out->pps_offset_ps;
            out->pps_offset_ps = (ns > 999999 || ns < -999999) ? 0 : ns * PS_PER_NS;
        }
        settings_sanitize(out);
    } else {
        settings_defaults(out);
    }
    return loc;
}

settings_write_t settings_plan_write(const uint8_t* const pages[2], uint32_t page_size, const settings_loc_t* loc)
{
    settings_write_t w;
    const uint32_t   slots = page_size / SETTINGS_RECORD_SIZE;
    w.sequence             = loc->found ? loc->sequence + 1u : 1u;

    if (loc->found) {
        // First erased slot after the latest record in its page
        for (uint32_t i = loc->offset / SETTINGS_RECORD_SIZE + 1u; i < slots; i++) {
            if (slot_erased(pages[loc->page] + i * SETTINGS_RECORD_SIZE)) {
                w.page        = loc->page;
                w.offset      = i * SETTINGS_RECORD_SIZE;
                w.erase_first = false;
                return w;
            }
        }
        // Page full: start over in the other one
        w.page        = (uint8_t)(1u - loc->page);
        w.offset      = 0;
        w.erase_first = true;
        return w;
    }
    // Nothing valid yet: use page 0, erasing unless it is blank
    w.page        = 0;
    w.offset      = 0;
    w.erase_first = !slot_erased(pages[0]);
    return w;
}
