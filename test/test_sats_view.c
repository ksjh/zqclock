#include "core/sats_view.h"
#include "test.h"

#include <stdio.h>

static bool feed(sats_view_t *v, const char *body, uint32_t ms) {
  char line[160];
  uint8_t ck = 0;
  for (const char *p = body; *p; p++)
    ck ^= (uint8_t)*p;
  snprintf(line, sizeof(line), "$%s*%02X", body, ck);
  nmea_sentence_t s;
  CHECK(nmea_split(line, &s) == NMEA_OK);
  return sats_view_update(v, &s, ms);
}

int main(void) {
  sats_view_t v;
  sats_view_init(&v);
  CHECK_EQ_INT(sats_view_total(&v, 0), -1);
  CHECK_EQ_INT(sats_view_used(&v, 0), -1);

  // NMEA 4.0, one GSV set per constellation
  CHECK(feed(&v,
             "GPGSV,2,1,06,02,45,123,40,05,30,200,38,07,10,050,,09,60,300,45",
             1000));
  CHECK(feed(&v, "GPGSV,2,2,06,13,20,100,30,15,15,250,", 1000));
  CHECK(feed(&v, "GLGSV,1,1,03,65,40,100,35,66,20,150,30,72,10,300,", 1000));
  CHECK(feed(&v, "GAGSV,1,1,02,02,30,090,33,11,45,200,40", 1000));
  CHECK_EQ_INT(sats_view_total(&v, 1000),
               6 + 3 + 2); // Galileo 02 is not GPS 02
  CHECK(!feed(&v,
              "GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,",
              1000));

  // NMEA 4.11, several signals per constellation: L1 sees 02 05 07,
  // L5 sees 02 05 and 30 (tracked on L5 only) -> 4 GPS satellites
  sats_view_init(&v);
  CHECK(
      feed(&v, "GPGSV,1,1,03,02,45,123,40,05,30,200,38,07,10,050,41,1", 2000));
  CHECK(
      feed(&v, "GPGSV,1,1,03,02,45,123,44,05,30,200,40,30,20,300,35,8", 2000));
  CHECK(feed(&v, "GBGSV,1,1,02,19,50,100,40,20,40,200,38,1", 2000));
  CHECK(feed(&v, "GBGSV,1,1,02,19,50,100,42,20,40,200,39,B", 2000));
  CHECK(feed(&v, "GQGSV,1,1,01,02,60,180,45,1", 2000));
  CHECK_EQ_INT(sats_view_total(&v, 2000), 4 + 2 + 1);

  // Many signal sets (receivers like the UM980): 14 sets, no slot limit
  sats_view_init(&v);
  const char *sigs = "12345678ABCDEF";
  for (int i = 0; i < 14; i++) {
    char b[96];
    snprintf(b, sizeof(b), "GPGSV,1,1,01,%02d,45,123,40,%c", i + 1, sigs[i]);
    CHECK(feed(&v, b, 3000));
  }
  CHECK_EQ_INT(sats_view_total(&v, 3000), 14);

  // Used from GSA, NMEA 4.11: talker GN with system IDs; more than 12
  // GPS satellites in two sentences, plus Galileo with overlapping IDs
  CHECK(feed(&v, "GNGSA,A,3,01,02,03,04,05,06,07,08,09,10,11,12,1.0,0.6,0.8,1",
             3000));
  CHECK(feed(&v, "GNGSA,A,3,13,14,,,,,,,,,,,1.0,0.6,0.8,1", 3000));
  CHECK(feed(&v, "GNGSA,A,3,01,02,03,,,,,,,,,,1.0,0.6,0.8,3", 3000));
  CHECK_EQ_INT(sats_view_used(&v, 3000), 14 + 3);

  // NMEA 4.0 GSA per talker
  sats_view_init(&v);
  CHECK(feed(&v, "GPGSA,A,3,02,05,07,,,,,,,,,,1.5,0.9,1.2", 100));
  CHECK(feed(&v, "GLGSA,A,3,65,66,,,,,,,,,,,1.5,0.9,1.2", 100));
  CHECK_EQ_INT(sats_view_used(&v, 100), 5);

  // GN GSV (no constellation) is not added to per-constellation GSV
  sats_view_init(&v);
  CHECK(feed(&v, "GPGSV,1,1,02,02,45,123,40,05,30,200,38", 100));
  CHECK(feed(&v, "GNGSV,1,1,02,02,45,123,40,05,30,200,38", 100));
  CHECK_EQ_INT(sats_view_total(&v, 100), 2);
  // ...but used alone, with extended IDs (Galileo 301.., BeiDou 401..)
  sats_view_init(&v);
  CHECK(feed(&v, "GNGSV,1,1,03,02,45,123,40,301,30,200,38,401,20,100,35", 100));
  CHECK_EQ_INT(sats_view_total(&v, 100), 3);

  // Window: satellites seen within the last 5..10 s
  sats_view_init(&v);
  CHECK(feed(&v, "GPGSV,1,1,02,02,45,123,40,05,30,200,38", 1000)); // window 0
  CHECK(feed(&v, "GPGSV,1,1,01,07,45,123,40", 6000));              // window 1
  CHECK_EQ_INT(sats_view_total(&v, 6000),
               3); // 02 05 still in the previous window
  CHECK_EQ_INT(sats_view_total(&v, 11000), 1);  // window 2: only 07 remains
  CHECK_EQ_INT(sats_view_total(&v, 16000), -1); // window 3: nothing
  // A long gap clears both windows at once
  CHECK(feed(&v, "GPGSV,1,1,01,09,45,123,40", 30000));
  CHECK_EQ_INT(sats_view_total(&v, 30000), 1);

  // Empty GSV: 0 in view, not unknown
  sats_view_init(&v);
  CHECK(feed(&v, "GPGSV,1,1,00", 100));
  CHECK_EQ_INT(sats_view_total(&v, 100), 0);

  // Per constellation and per signal; tracked = with C/N0, over all
  // messages of a set
  sats_view_init(&v);
  CHECK(feed(&v,
             "GPGSV,2,1,05,02,45,123,40,05,30,200,38,07,10,050,,09,60,300,45,1",
             1000));
  CHECK(feed(&v, "GPGSV,2,2,05,13,20,100,30,1", 1000));
  CHECK(feed(&v, "GPGSV,1,1,03,02,45,123,44,05,30,200,,30,20,300,35,8", 1000));
  CHECK(feed(&v, "GBGSV,1,1,02,19,50,100,40,20,40,200,38,3", 1000));
  CHECK(feed(&v, "GAGSV,1,1,01,11,45,200,40,7", 1000));
  CHECK(feed(&v, "GNGSA,A,3,02,05,09,13,,,,,,,,,1.0,0.6,0.8,1", 1000));
  CHECK_EQ_INT(sats_view_system_total(&v, SATS_GPS, 1000),
               6); // 02 05 07 09 13 30
  CHECK_EQ_INT(sats_view_system_used(&v, SATS_GPS, 1000), 4);
  CHECK_EQ_INT(sats_view_system_total(&v, SATS_BEIDOU, 1000), 2);
  CHECK_EQ_INT(sats_view_system_used(&v, SATS_BEIDOU, 1000), 0);
  sats_signal_t sig[8];
  const int ns = sats_view_signals(&v, 1000, sig, 8);
  CHECK_EQ_INT(ns, 4);
  // Sorted: GPS 1, GPS 8, Galileo 7, BeiDou 3
  CHECK(sig[0].sys == SATS_GPS && sig[0].signal == '1');
  CHECK_EQ_INT(sig[0].in_view, 5);
  CHECK_EQ_INT(sig[0].tracked, 4); // 07 without C/N0
  CHECK(sig[1].sys == SATS_GPS && sig[1].signal == '8');
  CHECK_EQ_INT(sig[1].tracked, 2);
  CHECK(sig[2].sys == SATS_GALILEO && sig[3].sys == SATS_BEIDOU);
  CHECK_EQ_STR(sats_signal_name(SATS_GPS, '1'), "L1");
  CHECK_EQ_STR(sats_signal_name(SATS_GPS, '8'), "L5Q");
  CHECK_EQ_STR(sats_signal_name(SATS_GALILEO, '7'), "E1BC");
  CHECK_EQ_STR(sats_signal_name(SATS_BEIDOU, '3'), "B1C");
  CHECK_EQ_STR(sats_signal_name(SATS_BEIDOU, 'B'), "B2I");
  CHECK_EQ_STR(sats_signal_name(SATS_GLONASS, '3'), "G2");
  CHECK_EQ_STR(sats_signal_name(SATS_GPS, '\0'), "-");
  CHECK_EQ_STR(sats_signal_name(SATS_GPS, '9'), "?");
  CHECK(sats_system_letter(SATS_BEIDOU) == 'C' &&
        sats_system_letter(SATS_GLONASS) == 'R');
  // Signal sets age out after two windows
  CHECK_EQ_INT(sats_view_signals(&v, 12000, sig, 8), 0);

  return TEST_RESULT();
}
