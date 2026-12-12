#include "settings.h"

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
    s->pps_offset_ns = 0;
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
    FIX(s->pps_offset_ns > -1000000 && s->pps_offset_ns < 1000000, pps_offset_ns);
    FIX(s->gps_baud == 9600 || s->gps_baud == 19200 || s->gps_baud == 38400 || s->gps_baud == 57600
            || s->gps_baud == 115200,
        gps_baud);
    FIX(s->tau_max_s >= 60 && s->tau_max_s <= 4000, tau_max_s);
    FIX(s->status_output <= 1, status_output);
    FIX(s->qerr_mode <= QERR_MODE_OFF, qerr_mode);
    FIX(s->ref_mode <= REF_PPS, ref_mode);
    FIX(s->gnss_tx <= GNSS_TX_OFF, gnss_tx);
    FIX(s->pps_format <= PPS_FORMAT_500MS, pps_format);
    if (s->cal_valid && s->k_e15 == 0) {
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

static bool record_valid(const uint8_t* r)
{
    if (get32(r) != MAGIC) return false;
    const unsigned version = r[8] | (unsigned)(r[9] << 8);
    const unsigned length  = r[10] | (unsigned)(r[11] << 8);
    if (version != SETTINGS_VERSION || length != sizeof(settings_t)) return false;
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
        memcpy(out, pages[loc.page] + loc.offset + SETTINGS_HEADER_SIZE, sizeof(settings_t));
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
