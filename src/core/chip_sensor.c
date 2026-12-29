#include "chip_sensor.h"

#include "units.h"

#define ADC_FULL_SCALE 4095
#define VREFINT_MV 1200
#define V25_UV 1430000
#define SLOPE_UV_PER_DEGC 4300

// Plausible range, somewhat wider than the operating range of the chip
#define VDD_MIN_MV 1900
#define VDD_MAX_MV 3700
#define TEMP_MIN_DEGC (-45)
#define TEMP_MAX_DEGC 130

// Rounded to nearest, half away from zero; den > 0
static int64_t div_round(int64_t num, int64_t den) {
  return (num >= 0 ? num + den / 2 : num - den / 2) / den;
}

chip_sensor_t chip_sensor_convert(uint32_t temp_sum, uint32_t ref_sum,
                                  uint32_t count) {
  chip_sensor_t r = {false, false, 0, 0};
  if (count < CHIP_SENSOR_MIN_COUNT || ref_sum == 0) {
    return r;
  }
  const int64_t vdd_mv_e1 =
      div_round((int64_t)VREFINT_MV * 10 * ADC_FULL_SCALE * count, ref_sum);
  if (vdd_mv_e1 < VDD_MIN_MV * 10 || vdd_mv_e1 > VDD_MAX_MV * 10) {
    return r;
  }
  r.vdd_valid = true;
  r.vdd_mv_e1 = (int32_t)vdd_mv_e1;

  const int64_t sensor_uv =
      div_round((int64_t)VREFINT_MV * UV_PER_MV * temp_sum, ref_sum);
  const int64_t temp_degc_e2 =
      25 * 100 + div_round((V25_UV - sensor_uv) * 100, SLOPE_UV_PER_DEGC);
  if (temp_degc_e2 >= TEMP_MIN_DEGC * 100 &&
      temp_degc_e2 <= TEMP_MAX_DEGC * 100) {
    r.temp_valid = true;
    r.temp_degc_e2 = (int32_t)temp_degc_e2;
  }
  return r;
}
