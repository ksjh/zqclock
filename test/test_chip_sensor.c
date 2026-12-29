#include "core/chip_sensor.h"
#include "test.h"

#define CHECK_NEAR(actual, expected, tol)                                      \
  CHECK((actual) >= (expected) - (tol) && (actual) <= (expected) + (tol))

// Conversions of a voltage in uV at VDD in mV, exact sum of n readings
static uint32_t sum_of(double uv, double vdd_mv, uint32_t n) {
  return (uint32_t)(uv / 1000.0 / vdd_mv * 4095.0 * n + 0.5);
}

int main(void) {
  const uint32_t n = 250;
  // 25 deg C at 3.3 V
  chip_sensor_t r = chip_sensor_convert(sum_of(1430000, 3300, n),
                                        sum_of(1200000, 3300, n), n);
  CHECK(r.temp_valid && r.vdd_valid);
  CHECK_NEAR(r.temp_degc_e2, 2500, 1);
  CHECK_NEAR(r.vdd_mv_e1, 33000, 1);

  // The temperature does not depend on VDD
  for (int mv = 2800; mv <= 3600; mv += 100) {
    // 40 deg C: 15 * 4.3 mV below V25
    r = chip_sensor_convert(sum_of(1430000 - 15 * 4300, mv, n),
                            sum_of(1200000, mv, n), n);
    CHECK(r.temp_valid && r.vdd_valid);
    CHECK_NEAR(r.temp_degc_e2, 4000, 2);
    CHECK_NEAR(r.vdd_mv_e1, mv * 10, 1);
  }

  // Below zero, and a warmer chip gives a lower voltage
  r = chip_sensor_convert(sum_of(1430000 + 35 * 4300, 3300, n),
                          sum_of(1200000, 3300, n), n);
  CHECK_NEAR(r.temp_degc_e2, -1000, 2);

  // The largest sums do not overflow (2000 conversions, src/hw/adc.c)
  r = chip_sensor_convert(sum_of(1430000, 3300, 2000),
                          sum_of(1200000, 3300, 2000), 2000);
  CHECK_NEAR(r.temp_degc_e2, 2500, 1);
  CHECK_NEAR(r.vdd_mv_e1, 33000, 1);

  // Too few conversions, none at all
  r = chip_sensor_convert(1774 * 15, 1489 * 15, 15);
  CHECK(!r.temp_valid && !r.vdd_valid);
  r = chip_sensor_convert(0, 0, 0);
  CHECK(!r.temp_valid && !r.vdd_valid);

  // No such channels (0 or full scale)
  r = chip_sensor_convert(0, 0, n);
  CHECK(!r.temp_valid && !r.vdd_valid);
  r = chip_sensor_convert(4095 * n, 4095 * n, n);
  CHECK(!r.temp_valid && !r.vdd_valid);
  // Reference, but no sensor
  r = chip_sensor_convert(0, sum_of(1200000, 3300, n), n);
  CHECK(!r.temp_valid && r.vdd_valid);
  r = chip_sensor_convert(4095 * n, sum_of(1200000, 3300, n), n);
  CHECK(!r.temp_valid && r.vdd_valid);

  return TEST_RESULT();
}
