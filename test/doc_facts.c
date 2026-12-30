/*
 * Prints facts about the firmware that the documentation states, taken
 * from the code itself, for tools/check_docs.py:
 *
 *   clock <MHz>
 *   keys <text id> <key> <key> ...     keys of each status sentence (all
 *                                       forms and parts of it)
 *
 * The status sentences are built from a report with every field set, so
 * every optional key appears.
 */
#include "core/clock.h"
#include "core/status_nmea.h"

#include <stdio.h>
#include <string.h>

// Appends the keys of a sentence ("$ZQTXT,nn,nn,<id>,<text>*hh": the names
// before '=') to `acc`, each once
static void collect_keys(const char *sentence, char *acc, size_t size) {
  const char *text = sentence;
  for (int commas = 0; *text && commas < 4; text++) {
    if (*text == ',')
      commas++;
  }
  const char *p = text;
  while (*p && *p != '*') {
    const char *eq = strchr(p, '=');
    if (!eq)
      break;
    char key[16];
    snprintf(key, sizeof(key), " %.*s ", (int)(eq - p), p);
    char padded[512];
    snprintf(padded, sizeof(padded), "%s ", acc);
    if (!strstr(padded, key)) {
      strncat(acc, key, size - strlen(acc) - 1);
      // drop the trailing blank of the key
      acc[strlen(acc) - 1] = '\0';
    }
    const char *semi = strchr(eq, ';');
    const char *star = strchr(eq, '*');
    if (!semi || (star && star < semi))
      break;
    p = semi + 1;
  }
}

static void print_keys(unsigned id, const char *acc) {
  printf("keys %u%s\n", id, acc);
}

int main(void) {
  char s[STATUS_SENTENCE_MAX];
  size_t n;

  printf("clock %d\n", ZQ_SYSCLK_MHZ);
  char acc[256];
  acc[0] = '\0';
  if (status_build_refused(s, sizeof(s)))
    collect_keys(s, acc, sizeof(acc));
  print_keys(STATUS_REFUSED_TEXT_ID, acc);

  acc[0] = '\0';
  n = status_build_id(s, sizeof(s), "1.0", 0x12345678u, ZQ_SYSCLK_MHZ, 'B');
  if (n)
    collect_keys(s, acc, sizeof(acc));
  print_keys(STATUS_ID_TEXT_ID, acc);

  status_report_t r;
  memset(&r, 0, sizeof(r));
  r.state = 'L';
  r.sats_view = 12;
  r.ref = 'G';
  for (int i = 0; i < 6; i++) {
    r.sys_used[i] = 1;
    r.sys_view[i] = 2;
  }
  r.cal_state = 'V';
  for (unsigned id = STATUS_MAIN_TEXT_ID; id <= STATUS_CAL_TEXT_ID; id++) {
    acc[0] = '\0';
    n = status_build(s, sizeof(s), id, &r);
    if (n)
      collect_keys(s, acc, sizeof(acc));
    print_keys(id, acc);
  }

  // 98: all three reply forms
  acc[0] = '\0';
  if (status_build_reply(s, sizeof(s), "X", "OK", "1"))
    collect_keys(s, acc, sizeof(acc));
  if (status_build_reply(s, sizeof(s), "X", "ERR", "ARG"))
    collect_keys(s, acc, sizeof(acc));
  if (status_build_reply(s, sizeof(s), "X", "CONF", "0000"))
    collect_keys(s, acc, sizeof(acc));
  print_keys(STATUS_REPLY_TEXT_ID, acc);

  // 99: both parts
  settings_t st;
  settings_defaults(&st);
  acc[0] = '\0';
  for (unsigned part = 1; part <= 2; part++) {
    if (status_build_settings(s, sizeof(s), part, &st))
      collect_keys(s, acc, sizeof(acc));
  }
  print_keys(STATUS_SETTINGS_TEXT_ID, acc);
  return 0;
}
