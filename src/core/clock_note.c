#include "clock_note.h"

#include <string.h>

#define MAGIC 0x5A51434Cu

static uint32_t check_of(const clock_note_t *n) {
  const uint32_t fields =
      (uint32_t)n->failures | (uint32_t)n->prefer_crystal << 8 |
      (uint32_t)n->starting << 16 | (uint32_t)n->crystal << 24;
  return ~(n->magic ^ fields ^ (n->early << 4));
}

static bool valid(const clock_note_t *n) {
  return n->magic == MAGIC && n->check == check_of(n) &&
         n->failures <= CLOCK_NOTE_MAX_FAILURES && n->prefer_crystal <= 1 &&
         n->starting <= 1 && n->crystal <= 1 &&
         n->early <= CLOCK_NOTE_MAX_EARLY;
}

void clock_note_boot(clock_note_t *n, bool power_on) {
  if (power_on || !valid(n)) {
    memset(n, 0, sizeof(*n));
    n->magic = MAGIC;
    n->check = check_of(n);
  } else if (n->starting) {
    clock_note_failed(n, n->crystal != 0, 0);
  }
}

void clock_note_failed(clock_note_t *n, bool crystal, uint32_t up_ms) {
  if (n->failures < CLOCK_NOTE_MAX_FAILURES) {
    n->failures++;
  }
  if (up_ms >= CLOCK_NOTE_EARLY_MS) {
    n->early = 0;
  } else if (n->early < CLOCK_NOTE_MAX_EARLY) {
    n->early++;
  }
  n->prefer_crystal = crystal ? 0 : 1;
  n->starting = 0;
  n->check = check_of(n);
}

bool clock_note_unusable(const clock_note_t *n) {
  return n->early >= CLOCK_NOTE_MAX_EARLY;
}

void clock_note_switching(clock_note_t *n, bool crystal) {
  n->starting = 1;
  n->crystal = crystal ? 1 : 0;
  n->check = check_of(n);
}

void clock_note_switched(clock_note_t *n) {
  n->starting = 0;
  n->check = check_of(n);
}
