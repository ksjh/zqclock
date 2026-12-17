/*
 * Satellites in view (GSV) and used (GSA), over all constellations and
 * signals.
 *
 * Counting satellite IDs instead of the totals in the sentences keeps the
 * count right in multi-constellation, multi-frequency output (NMEA 4.10+):
 * there a talker sends one GSV set per signal (L1, L2, L5, ...), so the same
 * satellite appears in several sets, and a receiver may track a satellite
 * on one signal only. Each satellite is a bit in a 256-bit map per
 * constellation; the count is the number of distinct (constellation, ID)
 * pairs seen within the last 5..10 s (two maps per constellation, swapped
 * every SATS_WINDOW_MS), so the number of signals or sentences per second
 * does not matter, and receivers that send GSV only every few seconds are
 * covered too.
 *
 * Constellation: from the talker (GP, GL, GA, GB/BD, GQ, GI); for GSA in
 * NMEA 4.10+ (talker GN) from the system ID field. GSV with talker GN (no
 * constellation information) is only counted if no constellation-specific
 * GSV is present, to avoid counting satellites twice.
 *
 * IDs up to 511 cover the extended numbering some receivers use in NMEA 4.0
 * output (e.g. Galileo 301.., BeiDou 401..), where the talker is GN and
 * only the ID range tells the constellations apart.
 *
 * Used: from GSA, which lists up to 12 satellites per sentence and has no
 * cap on the total (GGA's count is limited to 12 by some receivers).
 */
#ifndef SATS_VIEW_H
#define SATS_VIEW_H

#include <stdbool.h>
#include <stdint.h>

#include "nmea.h"

#define SATS_WINDOW_MS 5000u

enum {
  SATS_GPS,
  SATS_GLONASS,
  SATS_GALILEO,
  SATS_BEIDOU,
  SATS_QZSS,
  SATS_NAVIC,
  SATS_UNKNOWN,
  SATS_SYSTEMS
};

typedef struct {
  uint32_t bits[2][SATS_SYSTEMS]
               [16]; // [current, previous window][system][IDs 1..511]
  bool any[2];       // a sentence of this kind arrived in the window
} sats_set_t;

// Per signal (one GSV set): satellites in view and tracked (with C/N0)
#define SATS_SIGNAL_SLOTS 32

typedef struct {
  uint8_t sys;         // SATS_* constellation
  char signal;         // NMEA 4.10+ signal ID ('1'..'9', 'A'..), '\0' if none
  uint8_t in_view;     // total of the set (field 3)
  uint8_t tracked;     // satellites with C/N0 in the last complete set
  uint8_t tracked_acc; // accumulating over the messages of the current set
  bool used;
  uint32_t ms; // last update
} sats_signal_t;

typedef struct {
  sats_set_t view, used;
  sats_signal_t signal[SATS_SIGNAL_SLOTS];
  uint32_t epoch; // window number (now / SATS_WINDOW_MS) of `current`
  bool started;
} sats_view_t;

void sats_view_init(sats_view_t *v);

// Takes GSV and GSA sentences (others are ignored); returns true if used
bool sats_view_update(sats_view_t *v, const nmea_sentence_t *s,
                      uint32_t now_ms);

// Satellites in view / used; -1 if no GSV / GSA within the last 5..10 s
int sats_view_total(sats_view_t *v, uint32_t now_ms);
int sats_view_used(sats_view_t *v, uint32_t now_ms);

// Per constellation (SATS_GPS .. SATS_NAVIC): satellites in view / used,
// -1 if no GSV / GSA within the window
int sats_view_system_total(sats_view_t *v, int sys, uint32_t now_ms);
int sats_view_system_used(sats_view_t *v, int sys, uint32_t now_ms);

// Signal sets reported within the window, sorted by constellation and
// signal ID; returns how many were copied to out (at most max)
int sats_view_signals(sats_view_t *v, uint32_t now_ms, sats_signal_t *out,
                      int max);

// Short name of a signal in RINEX style, e.g. "L1", "L5", "E5a", "B1C";
// "all" for ID 0, "?" for an unknown ID and "-" without a signal ID
// (NMEA before 4.10)
const char *sats_signal_name(int sys, char signal);

// RINEX constellation letter: G R E C J I, '?' for unknown
char sats_system_letter(int sys);

#endif
