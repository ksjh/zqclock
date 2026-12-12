/*
 * Commands from the host port.
 *
 * Syntax: $ZQCMD,<command>[,<argument>]*hh, checksum required. The host
 * filter (host_filter.h) takes these lines out of the stream to the
 * receiver. Each one is answered with status sentence 98:
 *   CMD=<command>;OK=1             done
 *   CMD=<command>;ERR=<reason>     not done: UNKNOWN, ARG, STATE, TOKEN
 *   CMD=<command>;CONF=<token>     confirm by repeating it with the token
 * A line with a wrong checksum is answered with CMD=;ERR=CHECKSUM; a line
 * without the $...*hh framing is ignored.
 *
 *   LOOP,MANUAL | LOOP,AUTO   open or close the loop (as Advanced > Loop)
 *   EFC,<0..65535>            EFC PWM, only with the loop open (as > EFC)
 *   RECAL[,<token>]           new calibration (as > Recal)
 *   RESET[,<token>]           factory reset (as > Reset)
 *
 * RECAL and RESET take two steps, like the menu's confirmation: without a
 * token the reply carries one (4 hex digits); the same command with that
 * token within HOST_CMD_CONFIRM_MS executes it. A token is used once.
 */
#ifndef HOST_CMD_H
#define HOST_CMD_H

#include <stdbool.h>
#include <stdint.h>

#define HOST_CMD_CONFIRM_MS 10000u

typedef enum {
    HOST_CMD_INVALID, // checksum wrong, unknown command or bad argument: see err
    HOST_CMD_LOOP,    // value: 1 manual, 0 auto
    HOST_CMD_EFC,     // value: PWM
    HOST_CMD_RECAL,   // has_token, token
    HOST_CMD_RESET,
} host_cmd_kind_t;

typedef struct {
    host_cmd_kind_t kind;
    char            word[9];   // command as received (sanitised, for the reply)
    const char*     err;       // with HOST_CMD_INVALID: "CHECKSUM", "UNKNOWN" or "ARG"
    int32_t         value;
    bool            has_token;
    uint16_t        token;
} host_cmd_t;

// Is the line a $ZQCMD sentence at all (framing)? Then parses it into *c
// and returns true; otherwise false, and the line is to be ignored.
bool host_cmd_parse(const char* line, host_cmd_t* c);

// Confirmation tokens for RECAL and RESET
typedef struct {
    host_cmd_kind_t kind;
    uint16_t        token;
    uint32_t        issued_ms;
    bool            pending;
} host_confirm_t;

// A new token for `kind`; `seed` should vary (e.g. time and unit ID)
uint16_t host_confirm_issue(host_confirm_t* k, host_cmd_kind_t kind, uint32_t seed, uint32_t now_ms);
// True if `token` is the pending one for `kind` and still valid; uses it up
bool     host_confirm_check(host_confirm_t* k, host_cmd_kind_t kind, uint16_t token, uint32_t now_ms);

#endif
