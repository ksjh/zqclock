#include "civil_time.h"

#define SECONDS_PER_DAY 86400

/*
 * The algorithms shift the year to start on March 1st, so the leap day is
 * the last day of the (shifted) year, and work in 400-year eras of 146097
 * days. doy = day of year, yoe = year of era, doe = day of era.
 */
int32_t days_from_civil(int32_t year, unsigned month, unsigned day) {
  year -= (month <= 2);
  const int32_t era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = (unsigned)(year - era * 400); // [0, 399]
  const unsigned doy =
      (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1; // [0, 365]
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy; // [0, 146096]
  return era * 146097 + (int32_t)doe - 719468;
}

void civil_from_days(int32_t days, int32_t *year, unsigned *month,
                     unsigned *day) {
  days += 719468;
  const int32_t era = (days >= 0 ? days : days - 146096) / 146097;
  const unsigned doe = (unsigned)(days - era * 146097); // [0, 146096]
  const unsigned yoe =
      (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;    // [0, 399]
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100); // [0, 365]
  const unsigned mp = (5 * doy + 2) / 153;                      // [0, 11]
  *day = doy - (153 * mp + 2) / 5 + 1;
  *month = mp < 10 ? mp + 3 : mp - 9;
  *year = (int32_t)yoe + era * 400 + (*month <= 2);
}

int64_t civil_to_seconds(const civil_time_t *t) {
  const unsigned second = t->second > 59 ? 59 : t->second;
  return (int64_t)days_from_civil(t->year, t->month, t->day) * SECONDS_PER_DAY +
         t->hour * 3600 + t->minute * 60 + second;
}

void seconds_to_civil(int64_t seconds, civil_time_t *t) {
  // Floor division, so times before 1970 get a positive time of day.
  int64_t days = seconds / SECONDS_PER_DAY;
  int32_t sod = (int32_t)(seconds % SECONDS_PER_DAY);
  if (sod < 0) {
    sod += SECONDS_PER_DAY;
    days -= 1;
  }

  unsigned month, day;
  civil_from_days((int32_t)days, &t->year, &month, &day);
  t->month = (uint8_t)month;
  t->day = (uint8_t)day;
  t->hour = (uint8_t)(sod / 3600);
  t->minute = (uint8_t)(sod / 60 % 60);
  t->second = (uint8_t)(sod % 60);
}
