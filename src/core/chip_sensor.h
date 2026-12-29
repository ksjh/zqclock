/*
 * Chip temperature and supply voltage from the STM32F103's internal
 * temperature sensor and internal reference (VREFINT), for the status
 * output only: nothing in the control loop uses them.
 *
 * Both follow from sums of 12-bit conversions, which are ratios to VDD. The
 * reference is typically 1.20 V, so its reading gives VDD, and the ratio
 * sensor / reference gives the sensor voltage independently of VDD.
 *
 * Typical values of the STM32F103 datasheet: 1.43 V at 25 deg C, falling by
 * 4.3 mV per deg C. The part-to-part spread is large (V25 1.34 to 1.52 V,
 * i.e. some 20 deg C; VREFINT 1.16 to 1.24 V, i.e. 3 %): only changes are
 * meaningful, not the absolute values. The sensor follows the board, plus
 * the chip's own heating, which depends on the system clock.
 */
#ifndef CHIP_SENSOR_H
#define CHIP_SENSOR_H

#include <stdbool.h>
#include <stdint.h>

// fewest conversions per channel for a result
#define CHIP_SENSOR_MIN_COUNT 16u

typedef struct {
  bool temp_valid;
  bool vdd_valid;
  int32_t temp_degc_e2;
  int32_t vdd_mv_e1;
} chip_sensor_t;

// From the sums of `count` conversions (0..4095 each) of the sensor and of
// the reference. A value outside of what the chip can have is invalid (no
// such channel on a clone, for example), and without a valid reference both
// are.
chip_sensor_t chip_sensor_convert(uint32_t temp_sum, uint32_t ref_sum,
                                  uint32_t count);

#endif
