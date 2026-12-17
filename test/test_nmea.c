#include "core/nmea.h"
#include "test.h"

// Splits a copy of a literal; the sentence stays valid until the next call
static nmea_status_t split(const char* literal, nmea_sentence_t* s)
{
    static char buf[256];
    strncpy(buf, literal, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    return nmea_split(buf, s);
}

static void test_split(void)
{
    nmea_sentence_t s;

    // Widely published example sentence (checksum *76 is from the source, not computed here)
    CHECK_EQ_INT(split("$GPGGA,092750.000,5321.6802,N,00630.3372,W,1,8,1.03,61.7,M,55.2,M,,*76\r\n", &s), NMEA_OK);
    CHECK_EQ_INT(s.count, 15);
    CHECK_EQ_STR(s.field[0], "GPGGA");
    CHECK_EQ_STR(s.field[1], "092750.000");
    CHECK_EQ_STR(s.field[13], "");
    CHECK_EQ_STR(s.field[14], "");

    // Lower-case hex and no line ending are accepted
    CHECK_EQ_INT(split("$GPTXT,01,01,02,HW UBX-G60xx 00040007*72", &s), NMEA_OK);

    CHECK_EQ_INT(split("$GPGGA,092750.000,5321.6802,N,00630.3372,W,1,8,1.03,61.7,M,55.2,M,,*77\r\n", &s),
                 NMEA_ERR_CHECKSUM);
    CHECK_EQ_INT(s.count, 0);
    // Single corrupted character
    CHECK_EQ_INT(split("$GPGGA,092750.000,5321.6802,N,00630.3372,W,1,9,1.03,61.7,M,55.2,M,,*76\r\n", &s),
                 NMEA_ERR_CHECKSUM);

    CHECK_EQ_INT(split("GPGGA,1*00", &s), NMEA_ERR_FRAMING);       // no '$'
    CHECK_EQ_INT(split("$GPGGA,092750.000", &s), NMEA_ERR_FRAMING); // truncated, no '*'
    CHECK_EQ_INT(split("$GPGGA*", &s), NMEA_ERR_FRAMING);
    CHECK_EQ_INT(split("$GPGGA*7", &s), NMEA_ERR_FRAMING);
    CHECK_EQ_INT(split("$GPGGA*7G", &s), NMEA_ERR_FRAMING);
    CHECK_EQ_INT(split("$A*41xyz", &s), NMEA_ERR_FRAMING); // garbage after checksum
    CHECK_EQ_INT(split("", &s), NMEA_ERR_FRAMING);

    // 25 fields ('A' ^ ',' repeated 24 times cancels out -> checksum 'A' = 0x41)
    CHECK_EQ_INT(split("$A,,,,,,,,,,,,,,,,,,,,,,,,*41", &s), NMEA_ERR_TOO_MANY_FIELDS);
    CHECK_EQ_INT(split("$A,,,,,,,,,,,,,,,,,,,,,,,*6D", &s), NMEA_OK);
    CHECK_EQ_INT(s.count, 24);
}

static void test_is_type(void)
{
    nmea_sentence_t s;
    split("$GNGGA,000000.000,,,,,0,00,25.5,,,,,,*7A", &s);
    CHECK(nmea_is_type(&s, "GGA"));
    CHECK(!nmea_is_type(&s, "RMC"));
    split("$PCAS00*01", &s);
    CHECK(!nmea_is_type(&s, "S00"));
}

static void test_fixed(void)
{
    int32_t v;
    CHECK(nmea_parse_fixed("61.7", 1, &v) && v == 617);
    CHECK(nmea_parse_fixed("-3.4", 1, &v) && v == -34);
    CHECK(nmea_parse_fixed("-0.5", 1, &v) && v == -5);
    CHECK(nmea_parse_fixed("1.03", 1, &v) && v == 10); // truncated
    CHECK(nmea_parse_fixed("2", 2, &v) && v == 200);
    CHECK(nmea_parse_fixed("2.", 2, &v) && v == 200);
    CHECK(!nmea_parse_fixed("", 1, &v));
    CHECK(!nmea_parse_fixed("-", 1, &v));
    CHECK(!nmea_parse_fixed(".5", 1, &v));
    CHECK(!nmea_parse_fixed("1.2x", 1, &v));
    CHECK(!nmea_parse_fixed("1234567890", 0, &v)); // more than 9 integer digits
    CHECK(!nmea_parse_fixed("999999999", 2, &v));  // exceeds int32
    CHECK(!nmea_parse_fixed("1", 10, &v));
}

static void test_gga(void)
{
    nmea_sentence_t s;
    nmea_gga_t      g;

    split("$GPGGA,092750.000,5321.6802,N,00630.3372,W,1,8,1.03,61.7,M,55.2,M,,*76", &s);
    CHECK(nmea_parse_gga(&s, &g));
    CHECK(g.time.valid);
    CHECK_EQ_INT(g.time.hour, 9);
    CHECK_EQ_INT(g.time.minute, 27);
    CHECK_EQ_INT(g.time.second, 50);
    CHECK(g.position_valid);
    CHECK_EQ_INT(g.lat_deg_e7, 533613367);  // 53 + 21.6802/60
    CHECK_EQ_INT(g.lon_deg_e7, -65056200);  // -(6 + 30.3372/60)
    CHECK_EQ_INT(g.fix_quality, 1);
    CHECK_EQ_INT(g.num_sats, 8);
    CHECK(g.hdop_valid);
    CHECK_EQ_INT(g.hdop_centi, 103);
    CHECK(g.altitude_valid);
    CHECK_EQ_INT(g.altitude_dm, 617);
    CHECK(g.geoid_valid);
    CHECK_EQ_INT(g.geoid_sep_dm, 552);

    split("$GNGGA,145600.000,4935.12345,N,01102.54321,E,1,12,0.85,-3.4,M,47.9,M,,*53", &s);
    CHECK(nmea_parse_gga(&s, &g));
    CHECK_EQ_INT(g.lat_deg_e7, 495853908);
    CHECK_EQ_INT(g.lon_deg_e7, 110423868);
    CHECK_EQ_INT(g.altitude_dm, -34);

    // No fix: empty fields must not produce values
    split("$GNGGA,000000.000,,,,,0,00,25.5,,,,,,*7A", &s);
    CHECK(nmea_parse_gga(&s, &g));
    CHECK(g.time.valid);
    CHECK(!g.position_valid);
    CHECK_EQ_INT(g.fix_quality, 0);
    CHECK(!g.altitude_valid);
    CHECK(!g.geoid_valid);
    CHECK_EQ_INT(g.hdop_centi, 2550);

    // Wrong type
    split("$GPTXT,01,01,02,HW UBX-G60xx 00040007*72", &s);
    CHECK(!nmea_parse_gga(&s, &g));
}

static void test_rmc(void)
{
    nmea_sentence_t s;
    nmea_rmc_t      r;

    split("$GPRMC,092750.000,A,5321.6802,N,00630.3372,W,0.02,31.66,280511,,,A*43", &s);
    CHECK(nmea_parse_rmc(&s, &r));
    CHECK(r.active);
    CHECK(r.position_valid);
    CHECK(r.date.valid);
    CHECK_EQ_INT(r.date.day, 28);
    CHECK_EQ_INT(r.date.month, 5);
    CHECK_EQ_INT(r.date.year, 2011);

    split("$GNRMC,235959.000,A,4935.12345,N,01102.54321,E,0.00,0.00,311226,,,A,V*07", &s);
    CHECK(nmea_parse_rmc(&s, &r));
    CHECK_EQ_INT(r.date.day, 31);
    CHECK_EQ_INT(r.date.month, 12);
    CHECK_EQ_INT(r.time.second, 59);

    // Receiver without fix still reports a date
    split("$GNRMC,000001.000,V,,,,,,,010127,,,N,V*2D", &s);
    CHECK(nmea_parse_rmc(&s, &r));
    CHECK(!r.active);
    CHECK(!r.position_valid);
    CHECK(r.date.valid);
    CHECK_EQ_INT(r.date.year, 2027);
}

static void test_txt(void)
{
    nmea_sentence_t s;
    split("$GPTXT,01,01,02,IC=AT6558F-5N-32-1C580901*07", &s);
    CHECK_EQ_STR(nmea_txt_text(&s), "IC=AT6558F-5N-32-1C580901");
    split("$GNGGA,000000.000,,,,,0,00,25.5,,,,,,*7A", &s);
    CHECK(nmea_txt_text(&s) == NULL);
}

int main(void)
{
    test_split();
    test_is_type();
    test_fixed();
    test_gga();
    test_rmc();
    test_txt();
    return TEST_RESULT();
}
