#include "core/hse_check.h"
#include "test.h"

// RTC ticks of HSE / 128 that `hse_hz` gives in the measuring window
static uint32_t ticks_for(long hse_hz) {
  return (uint32_t)((int64_t)hse_hz * HSE_CHECK_WINDOW_CYCLES /
                    HSE_CHECK_HSI_HZ / HSE_CHECK_RTC_DIV);
}

int main(void) {
  // Prescaler counts down; reload after `period` ticks
  CHECK_EQ_INT(hse_check_div_ticks(30000, 22188, 0x8001), 7812);
  CHECK_EQ_INT(hse_check_div_ticks(5000, 30000, 0x8001), 7769);
  CHECK_EQ_INT(hse_check_div_ticks(100, 100, 0x8001), 0);

  CHECK_EQ_INT(ticks_for(10000000L), 7812);
  CHECK_EQ_INT(ticks_for(8000000L), 6250);
  // 7812 ticks are 9.9994 MHz (rounding down in the count)
  CHECK_EQ_INT(hse_check_hz(7812, HSE_CHECK_WINDOW_CYCLES), 9999360);
  CHECK_EQ_INT(hse_check_hz(1, 0), 0);
  CHECK_EQ_INT(hse_check_hz(UINT32_MAX, 1), INT32_MAX);

  // The OCXO, also with the HSI off by 5 % in either direction
  CHECK(hse_check_is_ocxo(7812, HSE_CHECK_WINDOW_CYCLES));
  CHECK(hse_check_is_ocxo(7812, HSE_CHECK_WINDOW_CYCLES * 95 / 100));
  CHECK(hse_check_is_ocxo(7812, HSE_CHECK_WINDOW_CYCLES * 105 / 100));
  // The Bluepill's 8 MHz crystal, the same
  CHECK(!hse_check_is_ocxo(6250, HSE_CHECK_WINDOW_CYCLES));
  CHECK(!hse_check_is_ocxo(6250, HSE_CHECK_WINDOW_CYCLES * 95 / 100));
  CHECK(!hse_check_is_ocxo(6250, HSE_CHECK_WINDOW_CYCLES * 105 / 100));
  // Limits
  CHECK(hse_check_is_ocxo(ticks_for(HSE_CHECK_MIN_HZ) + 1,
                          HSE_CHECK_WINDOW_CYCLES));
  CHECK(!hse_check_is_ocxo(ticks_for(HSE_CHECK_MIN_HZ) - 1,
                           HSE_CHECK_WINDOW_CYCLES));
  CHECK(!hse_check_is_ocxo(ticks_for(HSE_CHECK_MAX_HZ) + 1,
                           HSE_CHECK_WINDOW_CYCLES));
  CHECK(!hse_check_is_ocxo(0, HSE_CHECK_WINDOW_CYCLES));
  CHECK(!hse_check_is_ocxo(7812, 0));

  return TEST_RESULT();
}
