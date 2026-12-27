/*
 * Filter for the host -> receiver passthrough: lets every byte through,
 * except lines starting with "$??ZQQ" (NMEA queries to talker ZQ, i.e. to
 * this firmware) or "$ZQCMD" (commands, see host_cmd.h), which are
 * captured and handed to the application.
 *
 * The host may also send binary receiver protocols (u-blox UBX from
 * u-center), so the filter cannot work on whole lines. It only holds back
 * bytes after a '$' until the first six characters decide: if they match
 * neither prefix, the held bytes are released in order. If no further byte
 * comes within HOST_FILTER_TIMEOUT_MS, held bytes are released too, so a '$'
 * inside a binary frame never gets stuck. Another '$' releases them as well
 * and starts over, so a stray '$' or a line cut off does not take the query
 * after it along.
 */
#ifndef HOST_FILTER_H
#define HOST_FILTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HOST_FILTER_LINE_MAX 83
#define HOST_FILTER_TIMEOUT_MS 20u

typedef struct {
  char buf[HOST_FILTER_LINE_MAX + 1];
  uint8_t len;
  bool capturing;
  uint32_t last_ms;
} host_filter_t;

void host_filter_init(host_filter_t *f);

// Processes one byte. Bytes to forward are written to out (up to
// HOST_FILTER_LINE_MAX + 1), their number is returned. *query is set to the
// captured line (without CR/LF) when a query line is complete, else NULL.
size_t host_filter_byte(host_filter_t *f, char c, uint32_t now_ms, char *out,
                        const char **query);

// Releases held bytes after the timeout; returns their number
size_t host_filter_poll(host_filter_t *f, uint32_t now_ms, char *out);

#endif
