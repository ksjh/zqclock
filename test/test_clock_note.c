#include "core/clock_note.h"
#include "test.h"

#include <string.h>

int main(void) {
  clock_note_t n;

  // Random RAM after power-up, with and without the power-on flag
  memset(&n, 0xA5, sizeof(n));
  clock_note_boot(&n, false);
  CHECK_EQ_INT(n.failures, 0);
  CHECK_EQ_INT(n.prefer_crystal, 0);
  memset(&n, 0, sizeof(n));
  clock_note_boot(&n, false);
  CHECK_EQ_INT(n.failures, 0);

  // A restart without a failure changes nothing
  clock_note_switching(&n, false);
  clock_note_switched(&n);
  clock_note_boot(&n, false);
  CHECK_EQ_INT(n.failures, 0);
  CHECK_EQ_INT(n.prefer_crystal, 0);

  // Lost in bypass: crystal mode preferred after the restart, and kept
  clock_note_failed(&n, false, 100000);
  clock_note_boot(&n, false);
  CHECK_EQ_INT(n.failures, 1);
  CHECK_EQ_INT(n.prefer_crystal, 1);
  clock_note_boot(&n, false);
  CHECK_EQ_INT(n.failures, 1);
  CHECK_EQ_INT(n.prefer_crystal, 1);

  // Lost in crystal mode: back to bypass
  clock_note_failed(&n, true, 100000);
  clock_note_boot(&n, false);
  CHECK_EQ_INT(n.failures, 2);
  CHECK_EQ_INT(n.prefer_crystal, 0);

  // Hang while switching to the PLL in bypass, ended by the watchdog:
  // counted once
  clock_note_switching(&n, false);
  clock_note_boot(&n, false);
  CHECK_EQ_INT(n.failures, 3);
  CHECK_EQ_INT(n.prefer_crystal, 1);
  clock_note_boot(&n, false);
  CHECK_EQ_INT(n.failures, 3);

  // The count saturates
  for (int i = 0; i < 20; i++) {
    clock_note_failed(&n, false, 100000);
  }
  clock_note_boot(&n, false);
  CHECK_EQ_INT(n.failures, CLOCK_NOTE_MAX_FAILURES);

  // Early failures in a row make the clock unusable, over restarts; a
  // later failure starts the row again
  CHECK(!clock_note_unusable(&n));
  for (unsigned i = 1; i <= CLOCK_NOTE_MAX_EARLY; i++) {
    clock_note_failed(&n, true, 5000);
    clock_note_boot(&n, false);
    CHECK(clock_note_unusable(&n) == (i == CLOCK_NOTE_MAX_EARLY));
  }
  clock_note_failed(&n, true, CLOCK_NOTE_EARLY_MS - 1u);
  CHECK(clock_note_unusable(&n));
  clock_note_boot(&n, false);
  CHECK(clock_note_unusable(&n));
  clock_note_failed(&n, true, CLOCK_NOTE_EARLY_MS);
  CHECK(!clock_note_unusable(&n));

  // A changed byte makes the note invalid
  clock_note_t bad = n;
  bad.failures = 3;
  clock_note_boot(&bad, false);
  CHECK_EQ_INT(bad.failures, 0);
  CHECK_EQ_INT(bad.prefer_crystal, 0);

  // A power cycle clears it, even if the RAM kept its content
  clock_note_boot(&n, true);
  CHECK_EQ_INT(n.failures, 0);
  CHECK_EQ_INT(n.prefer_crystal, 0);

  return TEST_RESULT();
}
