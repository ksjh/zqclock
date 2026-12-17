/*
 * Proleptic Gregorian calendar <-> linear time.
 *
 * The day conversions are Howard Hinnant's days_from_civil/civil_from_days
 * (http://howardhinnant.github.io/date_algorithms.html). They are exact for
 * every date, so offset handling reduces to "convert, add seconds, convert
 * back" instead of special-casing month ends and leap years.
 */
#ifndef CIVIL_TIME_H
#define CIVIL_TIME_H

#include <stdint.h>

typedef struct {
  int32_t year;   // full year, e.g. 2026
  uint8_t month;  // 1..12
  uint8_t day;    // 1..31
  uint8_t hour;   // 0..23
  uint8_t minute; // 0..59
  uint8_t second; // 0..59 (no leap seconds, see civil_to_seconds)
} civil_time_t;

// Days since 1970-01-01 (negative before).
int32_t days_from_civil(int32_t year, unsigned month, unsigned day);
void civil_from_days(int32_t days, int32_t *year, unsigned *month,
                     unsigned *day);

// Seconds since 1970-01-01T00:00:00 (POSIX scale, i.e. leap seconds are not
// counted). A second value of 60 is treated as 59; the caller decides how to
// present a leap second.
int64_t civil_to_seconds(const civil_time_t *t);
void seconds_to_civil(int64_t seconds, civil_time_t *t);

#endif
