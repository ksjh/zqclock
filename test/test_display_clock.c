#include "core/display_clock.h"
#include "test.h"

static const nmea_time_t no_time = {0};

static nmea_time_t tm(int h, int m, int s) {
  return (nmea_time_t){true, (uint8_t)h, (uint8_t)m, (uint8_t)s};
}
static nmea_date_t dt(int d, int m, int y) {
  return (nmea_date_t){true, (uint8_t)d, (uint8_t)m, (uint16_t)y};
}

static void check(const display_clock_t *c, nmea_time_t t, int offset_h, int y,
                  int mo, int d, int h, int mi, int s) {
  civil_time_t out;
  bool date_valid = false;
  CHECK(display_clock_next_pps(c, &t, offset_h * 3600, &out, &date_valid));
  CHECK(date_valid);
  CHECK_EQ_INT(out.year, y);
  CHECK_EQ_INT(out.month, mo);
  CHECK_EQ_INT(out.day, d);
  CHECK_EQ_INT(out.hour, h);
  CHECK_EQ_INT(out.minute, mi);
  CHECK_EQ_INT(out.second, s);
}

int main(void) {
  display_clock_t c = {0};
  civil_time_t out;
  bool date_valid = true;

  // Before any RMC: time of day only
  nmea_time_t t = tm(23, 30, 0);
  CHECK(display_clock_next_pps(&c, &t, -2 * 3600, &out, &date_valid));
  CHECK(!date_valid);
  CHECK_EQ_INT(out.hour, 21);
  CHECK_EQ_INT(out.second, 1);
  CHECK(!display_clock_next_pps(&c, &no_time, 0, &out, &date_valid));

  // The bug case: 31 January with UTC+1 stays 31 January
  nmea_date_t d = dt(31, 1, 2026);
  t = tm(12, 0, 0);
  display_clock_set_date(&c, &d, &t);
  check(&c, tm(12, 0, 0), 1, 2026, 1, 31, 13, 0, 1);

  // +1 s carries over minute, hour and year
  d = dt(31, 12, 2026);
  t = tm(23, 59, 59);
  display_clock_set_date(&c, &d, &t);
  check(&c, tm(23, 59, 59), 0, 2027, 1, 1, 0, 0, 0);

  // GGA 00:00:00 arrives before the RMC with the new date
  check(&c, tm(0, 0, 0), 0, 2027, 1, 1, 0, 0, 1);
  check(&c, tm(0, 0, 0), 1, 2027, 1, 1, 1, 0, 1);

  // Negative offset across midnight and a leap day
  d = dt(1, 3, 2028);
  t = tm(2, 0, 0);
  display_clock_set_date(&c, &d, &t);
  check(&c, tm(2, 0, 0), -5, 2028, 2, 29, 21, 0, 1);

  // Leap second: 23:59:60 is shown like 23:59:59, i.e. 00:00:00 twice
  d = dt(31, 12, 2016);
  t = tm(23, 59, 60);
  display_clock_set_date(&c, &d, &t);
  check(&c, tm(23, 59, 60), 0, 2017, 1, 1, 0, 0, 0);

  // An RMC without a valid date keeps the previous date
  nmea_date_t invalid = {0};
  display_clock_set_date(&c, &invalid, &t);
  CHECK_EQ_INT(c.date.year, 2016);

  return TEST_RESULT();
}
