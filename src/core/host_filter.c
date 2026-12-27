#include "host_filter.h"

#include <string.h>

void host_filter_init(host_filter_t *f) {
  f->len = 0;
  f->capturing = false;
  f->last_ms = 0;
}

static size_t release(host_filter_t *f, char *out) {
  const size_t n = f->len;
  memcpy(out, f->buf, n);
  f->len = 0;
  f->capturing = false;
  return n;
}

// Does the held prefix still match "$??ZQQ" (queries) or "$ZQCMD" (commands)?
static bool matches(const host_filter_t *f, const char *pattern) {
  for (uint8_t i = 0; i < f->len && i < 6; i++) {
    if (pattern[i] != '?' && f->buf[i] != pattern[i])
      return false;
  }
  return true;
}

static bool prefix_ok(const host_filter_t *f) {
  return matches(f, "$??ZQQ") || matches(f, "$ZQCMD");
}

size_t host_filter_byte(host_filter_t *f, char c, uint32_t now_ms, char *out,
                        const char **query) {
  *query = NULL;
  f->last_ms = now_ms;

  if (!f->capturing) {
    if (c == '$') {
      f->capturing = true;
      f->buf[0] = c;
      f->len = 1;
      return 0;
    }
    out[0] = c;
    return 1;
  }

  if (c == '$') {
    // A new line starts: what is held was a stray '$' or a line cut off
    const size_t n = release(f, out);
    f->capturing = true;
    f->buf[0] = c;
    f->len = 1;
    return n;
  }
  if (c == '\n' && f->len >= 6) {
    // Complete query line (prefix matched, otherwise it was released)
    if (f->len > 0 && f->buf[f->len - 1] == '\r')
      f->len--;
    f->buf[f->len] = '\0';
    f->len = 0;
    f->capturing = false;
    *query = f->buf;
    return 0;
  }
  f->buf[f->len++] = c;
  if (!prefix_ok(f) || f->len >= HOST_FILTER_LINE_MAX) {
    // not for us: pass everything on in order
    return release(f, out);
  }
  return 0;
}

size_t host_filter_poll(host_filter_t *f, uint32_t now_ms, char *out) {
  if (f->capturing && now_ms - f->last_ms > HOST_FILTER_TIMEOUT_MS) {
    return release(f, out);
  }
  return 0;
}
