#include "core/fmt.h"
#include "core/locator.h"
#include "test.h"

static void check_locator(int32_t lat_deg_e7, int32_t lon_deg_e7,
                          const char *expected) {
  char buf[MAIDENHEAD_LEN + 1];
  maidenhead_locator(lat_deg_e7, lon_deg_e7, buf);
  CHECK_EQ_STR(buf, expected);
}

static void check_fixed(int32_t value, unsigned decimals,
                        const char *expected) {
  char buf[16];
  fmt_fixed(buf, sizeof(buf), value, decimals);
  CHECK_EQ_STR(buf, expected);
}

static void check_deg_min(int32_t coord_deg_e7, size_t size,
                          const char *expected) {
  char buf[16];
  fmt_deg_min(buf, size, coord_deg_e7);
  CHECK_EQ_STR(buf, expected);
}

int main(void) {
  // Expected values: 6-char prefixes are well-known (W1AW = FN31pr, Paris =
  // JN18eu); full 8-char strings from an exact rational reference
  // implementation.
  check_locator(417147750, -727272600, "FN31pr21");
  check_locator(488566000, 23522000, "JN18eu25");
  check_locator(495853908, 110423868, "JN59mo50");
  check_locator(-338688000, 1512093000, "QF56od51");
  check_locator(0, 0, "JJ00aa00");
  // Edges, including the poles and the antimeridian themselves
  check_locator(-900000000, -1800000000, "AA00aa00");
  check_locator(899999999, 1799999999, "RR99xx99");
  check_locator(900000000, 1800000000, "RR99xx99");

  check_fixed(617, 1, "61.7");
  check_fixed(-34, 1, "-3.4");
  // old floor()-based code printed "-1.5" here
  check_fixed(-5, 1, "-0.5");
  check_fixed(5, 1, "0.5");
  check_fixed(495853908, 7, "49.5853908");
  check_fixed(-65056200, 7, "-6.5056200");
  check_fixed(103, 2, "1.03");
  check_fixed(-2147483647 - 1, 0, "-2147483648");
  check_fixed(42, 0, "42");

  check_deg_min(495853908, 16, "4935.12345");
  check_deg_min(-65056200, 16, "630.33720");
  check_deg_min(110423868, 16, "1102.54321");
  // 8 characters on the display
  check_deg_min(495853908, 9, "4935.123");
  check_deg_min(1799999999, 16, "17959.99999");
  // largest fraction stays below 60'
  check_deg_min(9999999, 16, "059.99999");
  check_deg_min(0, 16, "000.00000");

  return TEST_RESULT();
}
