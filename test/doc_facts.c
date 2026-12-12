/*
 * Prints facts about the firmware that the documentation states, taken
 * from the code itself, for tools/check_docs.py:
 *
 *   clock <MHz>
 *   keys <text id> <key> <key> ...     keys of each status sentence
 *
 * The status sentences are built from a report with every field set, so
 * every optional key appears.
 */
#include "core/clock.h"
#include "core/status_nmea.h"

#include <stdio.h>
#include <string.h>

static void print_keys(unsigned id, const char* sentence)
{
    // "$ZQTXT,01,01,<id>,<text>*hh": keys are the names before '='
    const char* text = sentence;
    for (int commas = 0; *text && commas < 4; text++) {
        if (*text == ',') commas++;
    }
    printf("keys %u", id);
    const char* p = text;
    while (*p && *p != '*') {
        const char* eq = strchr(p, '=');
        if (!eq) break;
        printf(" %.*s", (int)(eq - p), p);
        const char* semi = strchr(eq, ';');
        const char* star = strchr(eq, '*');
        if (!semi || (star && star < semi)) break;
        p = semi + 1;
    }
    printf("\n");
}

int main(void)
{
    char   s[STATUS_SENTENCE_MAX];
    size_t n;

    printf("clock %d\n", ZQ_SYSCLK_MHZ);
    n = status_build_id(s, sizeof(s), "1.0", 0x12345678u);
    if (n) print_keys(STATUS_ID_TEXT_ID, s);

    status_report_t r;
    memset(&r, 0, sizeof(r));
    r.state     = 'L';
    r.sats_view = 12;
    r.ref       = 'G';
    for (int i = 0; i < 6; i++) {
        r.sys_used[i] = 1;
        r.sys_view[i] = 2;
    }
    r.cal_state = 'V';
    for (unsigned id = STATUS_MAIN_TEXT_ID; id <= STATUS_CAL_TEXT_ID; id++) {
        n = status_build(s, sizeof(s), id, &r);
        if (n) print_keys(id, s);
    }
    return 0;
}
