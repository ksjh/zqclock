#include "core/civil_time.h"
#include "test.h"

static void check_civil(int64_t seconds, int y, int mo, int d, int h, int mi,
                        int s) {
  civil_time_t t;
  seconds_to_civil(seconds, &t);
  CHECK_EQ_INT(t.year, y);
  CHECK_EQ_INT(t.month, mo);
  CHECK_EQ_INT(t.day, d);
  CHECK_EQ_INT(t.hour, h);
  CHECK_EQ_INT(t.minute, mi);
  CHECK_EQ_INT(t.second, s);
}

static int64_t secs(int y, int mo, int d, int h, int mi, int s) {
  civil_time_t t = {y,          (uint8_t)mo, (uint8_t)d,
                    (uint8_t)h, (uint8_t)mi, (uint8_t)s};
  return civil_to_seconds(&t);
}

int main(void) {
  // Known anchors
  CHECK_EQ_INT(days_from_civil(1970, 1, 1), 0);
  CHECK_EQ_INT(days_from_civil(2000, 3, 1), 11017);
  CHECK_EQ_INT(days_from_civil(1969, 12, 31), -1);
  CHECK_EQ_INT(secs(2026, 12, 10, 14, 56, 0), 1796914560);

  // Round trip over every day from 1900 to 2200 (covers 1900/2100 non-leap,
  // 2000 leap)
  unsigned leap_days = 0;
  for (int32_t z = days_from_civil(1900, 1, 1);
       z <= days_from_civil(2200, 12, 31); z++) {
    int32_t y;
    unsigned m, d;
    civil_from_days(z, &y, &m, &d);
    if (days_from_civil(y, m, d) != z) {
      CHECK_EQ_INT(days_from_civil(y, m, d), z);
      break;
    }
    if (m == 2 && d == 29)
      leap_days++;
  }
  // 1900..2200: years divisible by 4 = 76, minus 1900, 2100, 2200 = 73
  CHECK_EQ_INT(leap_days, 73);

  // The cases the old rollover code got wrong: 31st of long months
  check_civil(secs(2026, 1, 31, 12, 0, 0) + 3600, 2026, 1, 31, 13, 0, 0);
  check_civil(secs(2026, 7, 31, 12, 0, 0), 2026, 7, 31, 12, 0, 0);
  check_civil(secs(2026, 12, 31, 23, 30, 0) + 3600, 2027, 1, 1, 0, 30, 0);
  check_civil(secs(2026, 1, 30, 23, 30, 0) + 3600, 2026, 1, 31, 0, 30, 0);

  // Leap years, both directions
  check_civil(secs(2028, 2, 28, 23, 0, 0) + 3600, 2028, 2, 29, 0, 0, 0);
  check_civil(secs(2027, 2, 28, 23, 0, 0) + 3600, 2027, 3, 1, 0, 0, 0);
  check_civil(secs(2028, 3, 1, 0, 30, 0) - 3600, 2028, 2, 29, 23, 30, 0);
  check_civil(secs(2100, 3, 1, 0, 30, 0) - 3600, 2100, 2, 28, 23, 30, 0);
  check_civil(secs(2027, 1, 1, 0, 30, 0) - 3600, 2026, 12, 31, 23, 30, 0);

  // Negative times keep a positive time of day
  check_civil(-1, 1969, 12, 31, 23, 59, 59);

  // A leap second is clamped to :59
  CHECK_EQ_INT(secs(2016, 12, 31, 23, 59, 60), secs(2016, 12, 31, 23, 59, 59));

  return TEST_RESULT();
}
