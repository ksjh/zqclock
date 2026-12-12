#include "irig.h"

unsigned day_of_year(const civil_time_t* t)
{
    return (unsigned)(days_from_civil(t->year, t->month, t->day) - days_from_civil(t->year, 1, 1) + 1);
}

// Bit `bit` of a BCD digit
static uint16_t bcd_bit(unsigned digit, unsigned bit) { return ((digit >> bit) & 1u) ? IRIG_H_ONE_MS : IRIG_H_ZERO_MS; }

uint16_t irig_h_width_ms(const civil_time_t* utc)
{
    const unsigned n = utc->second > 59 ? 59 : utc->second;
    if (n == 0 || n % 10 == 9) {
        return IRIG_H_MARKER_MS; // Pr, P1..P5, P0
    }
    const unsigned doy = day_of_year(utc);
    if (n >= 10 && n <= 13) return bcd_bit(utc->minute % 10u, n - 10);
    if (n >= 15 && n <= 17) return bcd_bit(utc->minute / 10u, n - 15);
    if (n >= 20 && n <= 23) return bcd_bit(utc->hour % 10u, n - 20);
    if (n >= 25 && n <= 26) return bcd_bit(utc->hour / 10u, n - 25);
    if (n >= 30 && n <= 33) return bcd_bit(doy % 10u, n - 30);
    if (n >= 35 && n <= 38) return bcd_bit(doy / 10u % 10u, n - 35);
    if (n >= 40 && n <= 41) return bcd_bit(doy / 100u, n - 40);
    return IRIG_H_ZERO_MS; // index markers and control functions
}

bool irig_label_next(irig_labels_t* l, uint32_t e, uint32_t now_ms, bool aligned, bool have_time, int64_t time_s,
                     uint32_t rx_ms, int64_t* label_s)
{
    const bool     consecutive = (e == l->edge_seen + 1u) && l->edge_seen_ms != 0;
    const uint32_t prev_ms     = l->edge_seen_ms;
    l->edge_seen               = e;
    l->edge_seen_ms            = now_ms | 1u; // 0 means "never"

    if (!aligned) {
        l->valid = false;
        return false;
    }
    int64_t next;
    if (consecutive && have_time && (int32_t)(rx_ms - prev_ms) > 0) {
        next = time_s + 1; // time_s is the time of edge e
    } else if (l->valid && l->label_edge == e) {
        next = l->label_s + 1;
    } else {
        l->valid = false;
        return false;
    }
    l->label_s    = next;
    l->label_edge = e + 1u;
    l->valid      = true;
    *label_s      = next;
    return true;
}
