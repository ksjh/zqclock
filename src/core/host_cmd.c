#include "host_cmd.h"

#include "nmea.h"
#include "status_nmea.h"

#include <string.h>

// Whole field as a decimal number in [lo, hi]
static bool parse_int(const char* s, int32_t lo, int32_t hi, int32_t* v)
{
    if (!*s || strlen(s) > 6) return false;
    int32_t x = 0;
    for (const char* p = s; *p; p++) {
        if (*p < '0' || *p > '9') return false;
        x = x * 10 + (*p - '0'); // at most 6 digits: no overflow
    }
    if (x < lo || x > hi) return false;
    *v = x;
    return true;
}

// Exactly four hex digits
static bool parse_token(const char* s, uint16_t* t)
{
    if (strlen(s) != 4) return false;
    uint16_t v = 0;
    for (int i = 0; i < 4; i++) {
        const char c = s[i];
        const int  d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (d < 0) return false;
        v = (uint16_t)(v << 4 | (uint16_t)d);
    }
    *t = v;
    return true;
}

bool host_cmd_parse(const char* line, host_cmd_t* c)
{
    memset(c, 0, sizeof(*c));
    c->kind = HOST_CMD_INVALID;
    char buf[STATUS_SENTENCE_MAX];
    if (strlen(line) >= sizeof(buf)) return false;
    strcpy(buf, line);
    nmea_sentence_t s;
    const nmea_status_t st = nmea_split(buf, &s);
    if (st == NMEA_ERR_FRAMING) return false;
    if (st != NMEA_OK) {
        c->err = "CHECKSUM";
        return true;
    }
    if (strcmp(s.field[0], "ZQCMD") != 0) return false;

    // The command word, for the reply: up to 8 characters A-Z
    const char* w = s.count > 1 ? s.field[1] : "";
    size_t      i = 0;
    for (; w[i] && i < sizeof(c->word) - 1; i++) {
        c->word[i] = (w[i] >= 'A' && w[i] <= 'Z') ? w[i] : '?';
    }
    c->word[i]        = '\0';
    const char* arg   = s.count > 2 ? s.field[2] : NULL;
    const bool  extra = s.count > 3;

    if (strcmp(w, "SET") == 0) {
        const char* value = s.count > 3 ? s.field[3] : "";
        if (s.count == 4 && strlen(arg) >= 1 && strlen(arg) <= HOST_CMD_KEY_MAX && strlen(value) >= 1
            && strlen(value) <= HOST_CMD_VALUE_MAX) {
            c->kind = HOST_CMD_SET;
            strcpy(c->key, arg);
            strcpy(c->setting, value);
        } else {
            c->err = "ARG";
        }
        return true;
    }

    if (strcmp(w, "LOOP") == 0) {
        if (arg && !extra && (strcmp(arg, "MANUAL") == 0 || strcmp(arg, "AUTO") == 0)) {
            c->kind  = HOST_CMD_LOOP;
            c->value = arg[0] == 'M';
        } else {
            c->err = "ARG";
        }
    } else if (strcmp(w, "EFC") == 0) {
        if (arg && !extra && parse_int(arg, 0, 65535, &c->value)) {
            c->kind = HOST_CMD_EFC;
        } else {
            c->err = "ARG";
        }
    } else if (strcmp(w, "RECAL") == 0 || strcmp(w, "RESET") == 0) {
        const host_cmd_kind_t k = w[2] == 'C' ? HOST_CMD_RECAL : HOST_CMD_RESET;
        if (!arg && !extra) {
            c->kind = k;
        } else if (arg && !extra && parse_token(arg, &c->token)) {
            c->kind      = k;
            c->has_token = true;
        } else {
            c->err = "ARG";
        }
    } else {
        c->err = "UNKNOWN";
    }
    return true;
}

uint16_t host_confirm_issue(host_confirm_t* k, host_cmd_kind_t kind, uint32_t seed, uint32_t now_ms)
{
    // Not secret, only not repeatable by accident: mix seed and time
    uint32_t x = seed ^ (now_ms * 2654435761u);
    x ^= x >> 16;
    uint16_t t = (uint16_t)(x * 40503u >> 8);
    if (k->pending && t == k->token) t ^= 0x5A5Au; // a new token differs from the previous one
    k->kind      = kind;
    k->token     = t;
    k->issued_ms = now_ms;
    k->pending   = true;
    return t;
}

bool host_confirm_check(host_confirm_t* k, host_cmd_kind_t kind, uint16_t token, uint32_t now_ms)
{
    const bool ok = k->pending && k->kind == kind && k->token == token && now_ms - k->issued_ms <= HOST_CMD_CONFIRM_MS;
    k->pending    = false; // one attempt per token
    return ok;
}
