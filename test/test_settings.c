#include "core/settings.h"
#include "test.h"

#define PAGE 1024u

// Fake STM32F1 flash: erase sets 0xFF; programming half-words only clears bits
static uint8_t flash[2][PAGE];

static void fake_erase(uint8_t p) { memset(flash[p], 0xFF, PAGE); }

static void fake_program(uint8_t p, uint32_t off, const uint8_t* data, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        flash[p][off + i] &= data[i];
    }
}

static settings_loc_t load(settings_t* s)
{
    const uint8_t* const pages[2] = { flash[0], flash[1] };
    return settings_load(pages, PAGE, s);
}

// Full save; `cut` < record size simulates a power failure after that many bytes
static void save(const settings_t* s, uint32_t cut)
{
    settings_t           cur;
    const settings_loc_t loc       = load(&cur);
    const uint8_t* const pages[2]  = { flash[0], flash[1] };
    settings_write_t     w         = settings_plan_write(pages, PAGE, &loc);
    uint8_t              rec[SETTINGS_RECORD_SIZE];
    settings_encode(s, w.sequence, rec);
    if (w.erase_first) fake_erase(w.page);
    fake_program(w.page, w.offset, rec, cut < SETTINGS_RECORD_SIZE ? cut : SETTINGS_RECORD_SIZE);
}

// A record of another version (same layout), with a valid CRC
static void write_version(const settings_t* s, uint16_t version)
{
    uint8_t rec[SETTINGS_RECORD_SIZE];
    settings_encode(s, 7, rec);
    rec[8]              = (uint8_t)version;
    rec[9]              = (uint8_t)(version >> 8);
    const size_t   at  = SETTINGS_HEADER_SIZE + sizeof(settings_t);
    const uint32_t crc = settings_crc32(rec, at);
    for (int i = 0; i < 4; i++) rec[at + (size_t)i] = (uint8_t)(crc >> (8 * i));
    memset(flash, 0xFF, sizeof(flash));
    fake_program(0, 0, rec, SETTINGS_RECORD_SIZE);
}

int main(void)
{
    printf("record size %u bytes, %u per page\n", (unsigned)SETTINGS_RECORD_SIZE, (unsigned)(PAGE / SETTINGS_RECORD_SIZE));
    CHECK(SETTINGS_RECORD_SIZE % 4 == 0);

    // CRC-32 check value
    CHECK_EQ_INT(settings_crc32((const uint8_t*)"123456789", 9), 0xCBF43926u);

    settings_t s, d;
    settings_defaults(&d);

    // Garbage everywhere (e.g. old firmware data): defaults, page 0 erased first
    memset(flash, 0x5A, sizeof(flash));
    settings_loc_t loc = load(&s);
    CHECK(!loc.found);
    CHECK(memcmp(&s, &d, sizeof(s)) == 0);
    const uint8_t* const pages[2] = { flash[0], flash[1] };
    settings_write_t     w        = settings_plan_write(pages, PAGE, &loc);
    CHECK(w.erase_first);

    // Fresh flash, write and read back
    memset(flash, 0xFF, sizeof(flash));
    s.utc_offset_h = 1;
    s.k_ppt_e3        = 12345;
    s.cal_valid    = 1;
    save(&s, 1000);
    settings_t r;
    loc = load(&r);
    CHECK(loc.found);
    CHECK_EQ_INT(r.utc_offset_h, 1);
    CHECK_EQ_INT(r.k_ppt_e3, 12345);
    CHECK_EQ_INT(loc.sequence, 1);

    // Many saves: wraps through both pages several times, latest always wins
    for (int i = 0; i < 100; i++) {
        s.pwm0 = (uint16_t)(1000 + i);
        save(&s, 1000);
        loc = load(&r);
        if (r.pwm0 != 1000 + i) {
            CHECK_EQ_INT(r.pwm0, 1000 + i);
            break;
        }
    }
    CHECK_EQ_INT(loc.sequence, 101);

    // Power failure in the middle of a record: previous one stays
    for (uint32_t cut = 0; cut < SETTINGS_RECORD_SIZE; cut += 6) {
        s.pwm0 = 4242;
        save(&s, cut);
        loc = load(&r);
        CHECK_EQ_INT(r.pwm0, 1099);
        // the next complete save must still work after the broken one
    }
    s.pwm0 = 5000;
    save(&s, 1000);
    load(&r);
    CHECK_EQ_INT(r.pwm0, 5000);

    // Out-of-range values are replaced
    s.contrast     = 200;
    s.utc_offset_h = 20;
    s.gps_baud     = 1234;
    s.pps_format   = 7;
    CHECK(settings_sanitize(&s));
    CHECK_EQ_INT(s.pps_format, PPS_FORMAT_100MS);
    s.pps_format = PPS_FORMAT_500MS; // the highest code is valid
    CHECK(!settings_sanitize(&s));
    s.pps_format = PPS_FORMAT_100MS;
    CHECK_EQ_INT(settings_pps_width_ms(PPS_FORMAT_10MS), 10);
    CHECK_EQ_INT(settings_pps_width_ms(PPS_FORMAT_100MS), 100);
    CHECK_EQ_INT(settings_pps_width_ms(PPS_FORMAT_200MS), 200);
    CHECK_EQ_INT(settings_pps_width_ms(PPS_FORMAT_500MS), 500);
    CHECK_EQ_INT(settings_pps_width_ms(PPS_FORMAT_IRIG_H), 100);
    CHECK_EQ_INT(d.pps_format, PPS_FORMAT_100MS);
    CHECK_EQ_INT(s.contrast, d.contrast);
    CHECK_EQ_INT(s.utc_offset_h, d.utc_offset_h);
    CHECK_EQ_INT(s.gps_baud, 9600);
    CHECK(!settings_sanitize(&s));

    // settings_set(): every key, menu values only, *s unchanged on errors
    {
        settings_t a, b;
        settings_defaults(&a);
        a.cal_valid = 1;
        a.k_ppt_e3     = 12345;
        a.pwm0      = 40000;
        b           = a;
        CHECK_EQ_INT(settings_set(&a, "XX", "1"), SETTINGS_SET_KEY);
        CHECK_EQ_INT(settings_set(&a, "tm", "600"), SETTINGS_SET_KEY); // keys are upper case
        static const char* const bad[][2] = {
            { "UO", "15" },     { "UO", "-15" },      { "UO", "" },        { "UO", "+" },    { "UO", "1h" },
            { "DF", "dd-mm-yy" }, { "DF", "YY-MM-DD" }, { "CT", "101" },    { "CT", "-1" },   { "PO", "100000" },
            { "PO", "-100000" }, { "PO", "99999999" }, { "PO", "1.23" },  { "PO", "1." },   { "PO", ".5" },
            { "PO", "1.x" },     { "PO", "-" },        { "PO", "1,5" },   { "PO", "--1" },  { "PO", "100000.0" }, { "PF", "50" },     { "PF", "irigh" }, { "PF", "100ms" },
            { "TM", "1000" },   { "TM", "59" },       { "TM", "600s" },    { "GB", "4800" }, { "GB", "115201" },
            { "SO", "2" },      { "SO", "on" },       { "QM", "ON" },      { "RM", "GPS" },  { "GT", "OFF" },
        };
        for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
            if (settings_set(&a, bad[i][0], bad[i][1]) != SETTINGS_SET_VALUE) {
                fprintf(stderr, "accepted %s=%s\n", bad[i][0], bad[i][1]);
                test_failures++;
            }
        }
        CHECK(settings_user_equal(&a, &b));
        // Each key changes its own field and nothing else
        static const char* const good[][2] = {
            { "UO", "-14" }, { "DF", "dd.mm.yy" }, { "CT", "35" },    { "PO", "-99999.9" }, { "PF", "IRIGH" },
            { "TM", "3600" }, { "GB", "115200" },  { "SO", "0" },     { "QM", "OFF" },     { "RM", "PPS" },
            { "GT", "LISTEN" },
        };
        for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
            settings_t c = b;
            CHECK_EQ_INT(settings_set(&c, good[i][0], good[i][1]), SETTINGS_SET_OK);
            CHECK(!settings_user_equal(&c, &b));
            CHECK(!settings_sanitize(&c));
            CHECK_EQ_INT(c.k_ppt_e3, b.k_ppt_e3);
            CHECK_EQ_INT(c.pwm0, b.pwm0);
            CHECK_EQ_INT(c.cal_valid, b.cal_valid);
        }
        settings_t c = b;
        CHECK_EQ_INT(settings_set(&c, "UO", "+14"), SETTINGS_SET_OK);
        CHECK_EQ_INT(c.utc_offset_h, 14);
        CHECK_EQ_INT(settings_set(&c, "PO", "-452.6"), SETTINGS_SET_OK);
        CHECK_EQ_INT(c.pps_offset_ps, -452600);
        CHECK_EQ_INT(settings_set(&c, "PO", "-0.5"), SETTINGS_SET_OK);
        CHECK_EQ_INT(c.pps_offset_ps, -500);
        CHECK_EQ_INT(settings_set(&c, "PO", "+12"), SETTINGS_SET_OK);
        CHECK_EQ_INT(c.pps_offset_ps, 12000);
        CHECK_EQ_INT(settings_set(&c, "PO", "99999.9"), SETTINGS_SET_OK);
        CHECK_EQ_INT(c.pps_offset_ps, SETTINGS_PPS_OFFSET_MAX_PS);
        CHECK_EQ_INT(settings_set(&c, "PF", "10"), SETTINGS_SET_OK);
        CHECK_EQ_INT(c.pps_format, PPS_FORMAT_10MS);
        CHECK_EQ_INT(settings_set(&c, "GB", "38400"), SETTINGS_SET_OK);
        CHECK_EQ_INT(c.gps_baud, 38400);
        // Every menu value of Tau max and baud rate is accepted
        for (size_t i = 0; i < sizeof(settings_tau_values) / sizeof(settings_tau_values[0]); i++) {
            char t[8];
            snprintf(t, sizeof(t), "%u", settings_tau_values[i]);
            CHECK_EQ_INT(settings_set(&c, "TM", t), SETTINGS_SET_OK);
            CHECK_EQ_INT(c.tau_max_s, settings_tau_values[i]);
        }
    }

    // settings.h and doc/firmware.md give the writes per erase from this
    CHECK_EQ_INT(SETTINGS_RECORD_SIZE, 48);
    CHECK_EQ_INT(1024 / SETTINGS_RECORD_SIZE, 21);

    // Version 6 records (PPS offset in ns) are read and converted
    {
        settings_t v6;
        settings_defaults(&v6);
        v6.cal_valid     = 1;
        v6.k_ppt_e3         = 4242;
        v6.pps_offset_ps = -453; // the field held ns in version 6
        settings_t r6;
        write_version(&v6, 6);
        settings_loc_t l6 = load(&r6);
        CHECK(l6.found);
        CHECK_EQ_INT(r6.pps_offset_ps, -453000);
        CHECK_EQ_INT(r6.k_ppt_e3, 4242); // the calibration survives the update
        CHECK_EQ_INT(r6.cal_valid, 1);
        v6.pps_offset_ps = 200000; // 200 us: valid then, beyond the new range: 0
        write_version(&v6, 6);
        CHECK(load(&r6).found);
        CHECK_EQ_INT(r6.pps_offset_ps, 0);
        CHECK_EQ_INT(r6.k_ppt_e3, 4242);
        write_version(&v6, 5); // older versions stay unread
        CHECK(!load(&r6).found);
        write_version(&v6, 8); // and newer ones
        CHECK(!load(&r6).found);
    }
    {
        // The next save writes version 7 after the version 6 record
        settings_t s7;
        settings_defaults(&s7);
        memset(flash, 0xFF, sizeof(flash));
        save(&s7, 1000);
        CHECK_EQ_INT(flash[0][8], SETTINGS_VERSION);
        CHECK_EQ_INT(SETTINGS_VERSION, 7);
    }

    return TEST_RESULT();
}
