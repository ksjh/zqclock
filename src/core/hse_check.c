#include "hse_check.h"

uint32_t hse_check_div_ticks(uint32_t div_first, uint32_t div_last,
                             uint32_t period) {
  return div_first >= div_last ? div_first - div_last
                               : div_first + period - div_last;
}

long hse_check_hz(uint32_t rtc_ticks, uint32_t hsi_cycles) {
  if (hsi_cycles == 0) {
    return 0;
  }
  const uint64_t hz = (uint64_t)rtc_ticks * HSE_CHECK_RTC_DIV *
                      (uint64_t)HSE_CHECK_HSI_HZ / hsi_cycles;
  return hz > (uint64_t)INT32_MAX ? INT32_MAX : (long)hz;
}

bool hse_check_is_ocxo(uint32_t rtc_ticks, uint32_t hsi_cycles) {
  const long hz = hse_check_hz(rtc_ticks, hsi_cycles);
  return hz >= HSE_CHECK_MIN_HZ && hz <= HSE_CHECK_MAX_HZ;
}
