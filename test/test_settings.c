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
    s.k_e15        = 12345;
    s.cal_valid    = 1;
    save(&s, 1000);
    settings_t r;
    loc = load(&r);
    CHECK(loc.found);
    CHECK_EQ_INT(r.utc_offset_h, 1);
    CHECK_EQ_INT(r.k_e15, 12345);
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

    return TEST_RESULT();
}
