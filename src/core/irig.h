/*
 * IRIG time codes as pulse widths (DC level shift).
 *
 * IRIG-H (IRIG Standard 200-16, section 5.7, signal H001): one bit per
 * second, one frame per minute. Every pulse starts on the second (its
 * leading edge is the on-time reference), so the signal stays a valid PPS;
 * the width carries the bit: 0.2 s for binary 0 and index markers, 0.5 s
 * for binary 1, 0.8 s for the reference bit and position identifiers.
 *
 * Index count n = second of the minute:
 *    0       Pr (reference bit)
 *    9, 19, 29, 39, 49, 59   P1..P5, P0 (P0 just before the next Pr)
 *   10..13   minutes, units (weights 1, 2, 4, 8); 14 index;
 *            15..17 tens (10, 20, 40)
 *   20..23   hours, units; 24 index; 25..26 tens (10, 20)
 *   30..33   day of year, units; 34 index; 35..38 tens;
 *            40..41 hundreds (100, 200)
 *   50..58   control functions (not used here: 0)
 *   others   index markers
 * All values are those of the minute the frame belongs to, i.e. at its Pr.
 * Seconds and year are not part of format H.
 */
#ifndef IRIG_H_INCLUDED
#define IRIG_H_INCLUDED

#include "civil_time.h"

#include <stdbool.h>
#include <stdint.h>

#define IRIG_H_ZERO_MS 200u
#define IRIG_H_ONE_MS 500u
#define IRIG_H_MARKER_MS 800u

// Pulse width of the second `utc` (UTC; its second field is the index
// count) in an IRIG-H frame.
uint16_t irig_h_width_ms(const civil_time_t *utc);

// Day of the year, 1..366
unsigned day_of_year(const civil_time_t *t);

/*
 * Labels: which UTC second each output pulse belongs to. The width of a
 * pulse has to be known one second ahead, so when on-time edge e has been
 * armed (count e from the timebase), the label of edge e+1 is decided:
 *  - A time sentence received since edge e-1 describes GPS second e-1, so
 *    its "UTC at the next PPS" is the time of edge e, and edge e+1 is one
 *    second later. This assumes the receiver sends the sentences of a
 *    second after its PPS and within that second (usual for NMEA; one that
 *    is consistently more than a second late shifts every label by one).
 *  - Without such a sentence: the label of edge e plus one second, if edge
 *    e had one (holdover).
 * Only while the local timescale is aligned to GPS: while acquiring, a
 * phase step can change which second an edge belongs to, so the labels are
 * dropped and start over from a fresh sentence. Edges that were not seen
 * one by one (count jumped) also need a fresh sentence.
 */
typedef struct {
  uint32_t edge_seen;    // last edge count handled
  uint32_t edge_seen_ms; // when it was handled; 0: never
  int64_t label_s;       // UTC (POSIX seconds) of edge label_edge
  uint32_t label_edge;
  bool valid;
} irig_labels_t;

// Call once per new edge count e. have_time: a time sentence has been
// received, its next-PPS time is time_s (POSIX seconds) and it arrived at
// rx_ms. Returns true with *label_s = UTC of edge e+1, false if unknown.
bool irig_label_next(irig_labels_t *l, uint32_t e, uint32_t now_ms,
                     bool aligned, bool have_time, int64_t time_s,
                     uint32_t rx_ms, int64_t *label_s);

#endif
