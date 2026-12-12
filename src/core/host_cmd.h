/*
 * Commands from the host port.
 *
 * Syntax: $ZQCMD,<command>[,<argument>]*hh, checksum required. The host
 * filter (host_filter.h) takes these lines out of the stream to the
 * receiver. Each one is answered with status sentence 98:
 *   CMD=<command>;OK=1             done
 *   CMD=<command>;ERR=<reason>     not done: UNKNOWN, ARG, KEY, FORMAT, STATE, TOKEN
 *   CMD=<command>;CONF=<token>     confirm by repeating it with the token
 * A line with a wrong checksum is answered with CMD=;ERR=CHECKSUM; a line
 * without the $...*hh framing is ignored.
 *
 *   LOOP,MANUAL | LOOP,AUTO   open or close the loop (as Advanced > Loop)
 *   EFC,<0..65535>            EFC PWM, only with the loop open (as > EFC)
 *   RECAL[,<token>]           new calibration (as > Recal)
 *   RESET[,<token>]           factory reset (as > Reset)
 *   CAL,<KF>,<K>,<Z>,<KT>[,<token>]
 *                             store this calibration (values as sentence 97
 *                             reports them; another format KF is ERR=FORMAT)
 *   SET,<key>,<value>         one setting, key and value as sentence 99
 *                             reports them (settings_set() decides; an
 *                             unknown key is ERR=KEY, a bad value ERR=ARG)
 *
 * RECAL, RESET and CAL take two steps, like the menu's confirmation:
 * without a token the reply carries one (4 hex digits); the same command
 * with the same arguments and that token within HOST_CMD_CONFIRM_MS
 * executes it. A token is used once.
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
    HOST_CMD_SET,     // key, setting
    HOST_CMD_CAL,     // cal_format, value = K (1e-15 per step), pwm0, settle_s; has_token, token
} host_cmd_kind_t;

#define HOST_CMD_KEY_MAX   2  // characters of a settings key
#define HOST_CMD_VALUE_MAX 12 // characters of a settings value

typedef struct {
    host_cmd_kind_t kind;
    char            word[9];   // command as received (sanitised, for the reply)
    const char*     err;       // with HOST_CMD_INVALID: "CHECKSUM", "UNKNOWN" or "ARG"
    int32_t         value;
    bool            has_token;
    uint16_t        token;
    char            key[HOST_CMD_KEY_MAX + 1];     // SET
    char            setting[HOST_CMD_VALUE_MAX + 1]; // SET: the value as text
    uint16_t        cal_format; // CAL
    uint16_t        pwm0;
    uint16_t        settle_s;
    uint32_t        args_hash;  // arguments before the token, to bind a token to them
} host_cmd_t;

// Is the line a $ZQCMD sentence at all (framing)? Then parses it into *c
// and returns true; otherwise false, and the line is to be ignored.
bool host_cmd_parse(const char* line, host_cmd_t* c);

// Confirmation tokens for RECAL and RESET
typedef struct {
    host_cmd_kind_t kind;
    uint32_t        args_hash;
    uint16_t        token;
    uint32_t        issued_ms;
    bool            pending;
} host_confirm_t;

// A new token for the command `c`; `seed` should vary (e.g. time and unit ID)
uint16_t host_confirm_issue(host_confirm_t* k, const host_cmd_t* c, uint32_t seed, uint32_t now_ms);
// True if c->token is the pending one for the same command with the same
// arguments, and still valid; uses it up
bool     host_confirm_check(host_confirm_t* k, const host_cmd_t* c, uint32_t now_ms);

#endif
