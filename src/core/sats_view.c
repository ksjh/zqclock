#include "sats_view.h"

#include <string.h>

void sats_view_init(sats_view_t *v) { memset(v, 0, sizeof(*v)); }

// Moves the window forward to now: current becomes previous (or both are
// cleared after a longer gap)
static void advance(sats_view_t *v, uint32_t now_ms) {
  const uint32_t epoch = now_ms / SATS_WINDOW_MS;
  if (!v->started) {
    v->started = true;
    v->epoch = epoch;
    return;
  }
  const uint32_t gap = epoch - v->epoch;
  if (gap == 0) {
    return;
  }
  sats_set_t *sets[2] = {&v->view, &v->used};
  for (int k = 0; k < 2; k++) {
    sats_set_t *s = sets[k];
    if (gap == 1) {
      memcpy(s->bits[1], s->bits[0], sizeof(s->bits[0]));
      s->any[1] = s->any[0];
    } else {
      memset(s->bits[1], 0, sizeof(s->bits[1]));
      s->any[1] = false;
    }
    memset(s->bits[0], 0, sizeof(s->bits[0]));
    s->any[0] = false;
  }
  v->epoch = epoch;
}

static int system_of_talker(const char *t) {
  if (t[0] == 'G' && t[1] == 'P')
    return SATS_GPS;
  if (t[0] == 'G' && t[1] == 'L')
    return SATS_GLONASS;
  if (t[0] == 'G' && t[1] == 'A')
    return SATS_GALILEO;
  if ((t[0] == 'G' && t[1] == 'B') || (t[0] == 'B' && t[1] == 'D'))
    return SATS_BEIDOU;
  if (t[0] == 'G' && t[1] == 'Q')
    return SATS_QZSS;
  if (t[0] == 'G' && t[1] == 'I')
    return SATS_NAVIC;
  // GN and others
  return SATS_UNKNOWN;
}

// NMEA 4.10+ system ID (GSA field 18): 1 GPS, 2 GLONASS, 3 Galileo,
// 4 BeiDou, 5 QZSS, 6 NavIC
static int system_of_id(int32_t id) {
  static const int map[] = {SATS_UNKNOWN, SATS_GPS,  SATS_GLONASS, SATS_GALILEO,
                            SATS_BEIDOU,  SATS_QZSS, SATS_NAVIC};
  return (id >= 1 && id <= 6) ? map[id] : SATS_UNKNOWN;
}

static void mark(sats_set_t *s, int sys, const char *field) {
  int32_t id;
  if (field[0] && nmea_parse_fixed(field, 0, &id) && id >= 1 && id <= 511) {
    s->bits[0][sys][id >> 5] |= 1u << (id & 31);
  }
}

static bool signal_fresh(const sats_signal_t *e, uint32_t now_ms) {
  return e->used && now_ms - e->ms <= 2u * SATS_WINDOW_MS;
}

// Slot for (sys, signal): the existing one, else a free or stale one
static sats_signal_t *signal_slot(sats_view_t *v, uint8_t sys, char signal,
                                  uint32_t now_ms) {
  for (int i = 0; i < SATS_SIGNAL_SLOTS; i++) {
    sats_signal_t *e = &v->signal[i];
    if (e->used && e->sys == sys && e->signal == signal) {
      return e;
    }
  }
  for (int i = 0; i < SATS_SIGNAL_SLOTS; i++) {
    sats_signal_t *e = &v->signal[i];
    if (!signal_fresh(e, now_ms)) {
      memset(e, 0, sizeof(*e));
      e->used = true;
      e->sys = sys;
      e->signal = signal;
      return e;
    }
  }
  return NULL;
}

bool sats_view_update(sats_view_t *v, const nmea_sentence_t *s,
                      uint32_t now_ms) {
  if (nmea_is_type(s, "GSV") && s->count >= 4) {
    // $ttGSV,<msgs>,<msg>,<in view>{,<sv>,<elev>,<az>,<cno>}[,<signal>]
    advance(v, now_ms);
    const int sys = system_of_talker(s->field[0]);
    unsigned tracked = 0;
    for (unsigned f = 4; f + 3 < s->count; f += 4) {
      mark(&v->view, sys, s->field[f]);
      if (s->field[f][0] && s->field[f + 3][0]) {
        // C/N0 present: the satellite is tracked on this signal
        tracked++;
      }
    }
    v->view.any[0] = true;

    // Per signal set
    const char signal =
        ((s->count - 4u) % 4u == 1u) ? s->field[s->count - 1u][0] : '\0';
    int32_t msgs, msg, n;
    if (nmea_parse_fixed(s->field[1], 0, &msgs) &&
        nmea_parse_fixed(s->field[2], 0, &msg) &&
        nmea_parse_fixed(s->field[3], 0, &n) && n >= 0 && n <= 255) {
      sats_signal_t *e = signal_slot(v, (uint8_t)sys, signal, now_ms);
      if (e) {
        if (msg == 1) {
          e->tracked_acc = 0;
        }
        e->tracked_acc = (uint8_t)(e->tracked_acc + tracked);
        if (msg == msgs) {
          // set complete
          e->tracked = e->tracked_acc;
        }
        e->in_view = (uint8_t)n;
        e->ms = now_ms;
      }
    }
    return true;
  }
  if (nmea_is_type(s, "GSA") && s->count >= 15) {
    // $ttGSA,<mode>,<fix>,<sv1>..<sv12>,<pdop>,<hdop>,<vdop>[,<system id>]
    advance(v, now_ms);
    int sys = system_of_talker(s->field[0]);
    int32_t id;
    if (s->count >= 19 && nmea_parse_fixed(s->field[18], 0, &id)) {
      sys = system_of_id(id);
    }
    for (unsigned f = 3; f < 15; f++) {
      mark(&v->used, sys, s->field[f]);
    }
    v->used.any[0] = true;
    return true;
  }
  return false;
}

static int popcount32(uint32_t x) {
  int n = 0;
  for (; x; x &= x - 1u)
    n++;
  return n;
}

static int count_system(const sats_set_t *s, int sys) {
  int n = 0;
  for (int w = 0; w < 16; w++) {
    n += popcount32(s->bits[0][sys][w] | s->bits[1][sys][w]);
  }
  return n;
}

static int count(sats_view_t *v, sats_set_t *s, uint32_t now_ms) {
  advance(v, now_ms);
  if (!s->any[0] && !s->any[1]) {
    return -1;
  }
  int known = 0;
  for (int sys = 0; sys < SATS_UNKNOWN; sys++) {
    known += count_system(s, sys);
  }
  // Satellites without a constellation (talker GN) only if nothing else
  // is known, as they are the same satellites again otherwise
  return known > 0 ? known : count_system(s, SATS_UNKNOWN);
}

int sats_view_total(sats_view_t *v, uint32_t now_ms) {
  return count(v, &v->view, now_ms);
}

int sats_view_used(sats_view_t *v, uint32_t now_ms) {
  return count(v, &v->used, now_ms);
}

int sats_view_system_total(sats_view_t *v, int sys, uint32_t now_ms) {
  advance(v, now_ms);
  return (v->view.any[0] || v->view.any[1]) ? count_system(&v->view, sys) : -1;
}

int sats_view_system_used(sats_view_t *v, int sys, uint32_t now_ms) {
  advance(v, now_ms);
  return (v->used.any[0] || v->used.any[1]) ? count_system(&v->used, sys) : -1;
}

static int signal_order(char c) { return c == '\0' ? -1 : c; }

int sats_view_signals(sats_view_t *v, uint32_t now_ms, sats_signal_t *out,
                      int max) {
  int n = 0;
  for (int i = 0; i < SATS_SIGNAL_SLOTS && n < max; i++) {
    if (signal_fresh(&v->signal[i], now_ms)) {
      out[n++] = v->signal[i];
    }
  }
  // Insertion sort by constellation, then signal ID
  for (int i = 1; i < n; i++) {
    const sats_signal_t x = out[i];
    int j = i - 1;
    while (j >= 0 && (out[j].sys > x.sys ||
                      (out[j].sys == x.sys &&
                       signal_order(out[j].signal) > signal_order(x.signal)))) {
      out[j + 1] = out[j];
      j--;
    }
    out[j + 1] = x;
  }
  return n;
}

char sats_system_letter(int sys) {
  static const char letters[] = "GRECJI";
  return (sys >= 0 && sys < SATS_UNKNOWN) ? letters[sys] : '?';
}

// NMEA 4.11 signal IDs (Table "GNSS identification", signal ID column)
const char *sats_signal_name(int sys, char signal) {
  if (signal == '\0') {
    return "-";
  }
  if (signal == '0') {
    // NMEA 4.11: all signals
    return "all";
  }
  static const char *const gps[] = {"L1",   "L1P",  "L1M", "L2P",
                                    "L2CM", "L2CL", "L5I", "L5Q"};
  static const char *const glonass[] = {"G1", "G1P", "G2", "G2P"};
  static const char *const galileo[] = {"E5a",  "E5b", "E5",  "E6A",
                                        "E6BC", "E1A", "E1BC"};
  static const char *const beidou[] = {"B1I", "B1Q", "B1C",  "B1A",
                                       "B2a", "B2b", "B2ab", "B3I",
                                       "B3Q", "B3A", "B2I",  "B2Q"};
  static const char *const qzss[] = {"L1",   "L1CD", "L1CP", "LIS", "L2CM",
                                     "L2CL", "L5I",  "L5Q",  "L6D", "L6E"};
  static const char *const navic[] = {"L5", "S", "L5RS", "SRS", "L1"};
  const char *const *table;
  int size;
  switch (sys) {
  case SATS_GPS:
    table = gps, size = (int)(sizeof(gps) / sizeof(gps[0]));
    break;
  case SATS_GLONASS:
    table = glonass, size = (int)(sizeof(glonass) / sizeof(glonass[0]));
    break;
  case SATS_GALILEO:
    table = galileo, size = (int)(sizeof(galileo) / sizeof(galileo[0]));
    break;
  case SATS_BEIDOU:
    table = beidou, size = (int)(sizeof(beidou) / sizeof(beidou[0]));
    break;
  case SATS_QZSS:
    table = qzss, size = (int)(sizeof(qzss) / sizeof(qzss[0]));
    break;
  case SATS_NAVIC:
    table = navic, size = (int)(sizeof(navic) / sizeof(navic[0]));
    break;
  default:
    return "?";
  }
  int idx;
  if (signal >= '1' && signal <= '9') {
    idx = signal - '1';
  } else if (signal >= 'A' && signal <= 'F') {
    idx = 9 + (signal - 'A');
  } else {
    return "?";
  }
  return idx < size ? table[idx] : "?";
}
