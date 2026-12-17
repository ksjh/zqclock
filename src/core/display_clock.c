#include "display_clock.h"

static uint32_t seconds_of_day(const nmea_time_t *t) {
  return t->hour * 3600u + t->minute * 60u + (t->second > 59 ? 59u : t->second);
}

void display_clock_set_date(display_clock_t *clock, const nmea_date_t *date,
                            const nmea_time_t *time) {
  if (!date->valid) {
    return;
  }
  clock->date = *date;
  clock->date_sod = time->valid ? seconds_of_day(time) : 0;
}

bool display_clock_next_pps(const display_clock_t *clock,
                            const nmea_time_t *time, int32_t offset_seconds,
                            civil_time_t *out, bool *date_valid) {
  if (!time->valid) {
    return false;
  }
  const uint32_t sod = seconds_of_day(time);
  // without a date, only the time of day is meaningful
  int32_t days = 0;
  *date_valid = clock->date.valid;
  if (clock->date.valid) {
    days =
        days_from_civil(clock->date.year, clock->date.month, clock->date.day);
    if (sod < clock->date_sod) {
      days += 1;
    }
  }
  seconds_to_civil((int64_t)days * 86400 + sod + 1 + offset_seconds, out);
  return true;
}
