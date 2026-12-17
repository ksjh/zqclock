/*
 * Writes a dump of the two settings pages, built with the firmware's own
 * settings_encode, and the lines tools/zqclock_flash_settings.py --brief
 * must print for it. The test settings_dump (CMakeLists.txt) compares
 * them, so the Python decoder follows the record layout of the firmware.
 *
 * Usage: settings_fixture <dump.bin> <expected.txt>
 */
#include "core/settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGE 1024u

static uint8_t pages[2 * PAGE];

static void fmt_milli(char* out, size_t n, long v)
{
    snprintf(out, n, "%s%ld.%03ld", v < 0 ? "-" : "", labs(v) / 1000, labs(v) % 1000);
}

static void fmt_tenth_ns(char* out, size_t n, long ps)
{
    const long t = labs(ps) / 100;
    snprintf(out, n, "%s%ld.%ld", ps < 0 ? "-" : "", t / 10, t % 10);
}

static void put(FILE* f, const settings_t* s, unsigned page, unsigned slot, uint32_t seq, int in_use)
{
    uint8_t rec[SETTINGS_RECORD_SIZE];
    settings_encode(s, seq, rec);
    memcpy(pages + page * PAGE + slot * SETTINGS_RECORD_SIZE, rec, sizeof(rec));
    char k[24], po[24];
    fmt_milli(k, sizeof(k), s->k_ppt_e3);
    fmt_tenth_ns(po, sizeof(po), s->pps_offset_ps);
    fprintf(f,
            "page=%u slot=%u seq=%lu ver=%d K=%s Z=%u KT=%u cal=%u UO=%d DF=%u CT=%u PO=%s PF=%u TM=%u GB=%lu "
            "SO=%u QM=%u RM=%u GT=%u%s\n",
            page, slot, (unsigned long)seq, SETTINGS_VERSION, k, s->pwm0, s->cal_settle_s, s->cal_valid,
            s->utc_offset_h, s->date_format, s->contrast, po, s->pps_format, s->tau_max_s, (unsigned long)s->gps_baud,
            s->status_output, s->qerr_mode, s->ref_mode, s->gnss_tx, in_use ? " in_use" : "");
}

int main(int argc, char** argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: settings_fixture <dump.bin> <expected.txt>\n");
        return 2;
    }
    FILE* exp = fopen(argv[2], "w");
    if (!exp) return 1;
    memset(pages, 0xFF, sizeof(pages));

    settings_t s;
    settings_defaults(&s);
    put(exp, &s, 0, 0, 1, 0); // defaults, before a calibration

    s.cal_valid    = 1;
    s.k_ppt_e3        = -10123; // negative slope, three decimals
    s.pwm0         = 65535;
    s.cal_settle_s = 12;
    put(exp, &s, 0, 1, 2, 0);

    s.pwm0          = 34889;
    s.utc_offset_h  = -5;
    s.date_format   = 5;
    s.contrast      = 70;
    s.pps_offset_ps = -452600; // -452.6 ns
    s.pps_format    = PPS_FORMAT_IRIG_H;
    s.tau_max_s     = 600;
    s.gps_baud      = 460800;
    s.status_output = 1;
    s.qerr_mode     = QERR_MODE_OFF;
    s.ref_mode      = REF_PPS;
    s.gnss_tx       = GNSS_TX_OFF;
    put(exp, &s, 0, 2, 3, 0);

    // The newest record is on the other page (after a page change)
    s.pwm0 = 34901;
    put(exp, &s, 1, 0, 4, 1);
    fclose(exp);

    // Half-written record after the last valid one on page 1: not listed
    memset(pages + PAGE + SETTINGS_RECORD_SIZE, 0x00, 20);

    FILE* f = fopen(argv[1], "wb");
    if (!f) return 1;
    const size_t n = fwrite(pages, 1, sizeof(pages), f);
    fclose(f);
    return n == sizeof(pages) ? 0 : 1;
}
