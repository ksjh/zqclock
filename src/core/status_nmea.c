#include "status_nmea.h"

#include "calibration.h"
#include "clock.h"

#include "fmt.h"
#include "nmea.h"

#include <stdio.h>
#include <string.h>

// Printable ASCII without the NMEA reserved characters
static bool valid_text_char(char c) {
  if (c < 0x20 || c > 0x7E)
    return false;
  return strchr("$*,!\\^~", c) == NULL;
}

size_t status_sentence(char *out, size_t size, unsigned text_id,
                       const char *text) {
  return status_sentence_part(out, size, 1, 1, text_id, text);
}

size_t status_sentence_part(char *out, size_t size, unsigned total,
                            unsigned part, unsigned text_id, const char *text) {
  const size_t len = strlen(text);
  if (len > STATUS_TEXT_MAX || text_id < 1 || text_id > 99 || total < 1 ||
      total > 99 || part < 1 || part > total) {
    return 0;
  }
  for (size_t i = 0; i < len; i++) {
    if (!valid_text_char(text[i]))
      return 0;
  }
  // the numbers are two digits (checked above); the compiler assumes up to ten
  char body[112];
  snprintf(body, sizeof(body), "ZQTXT,%02u,%02u,%02u,%s", total, part, text_id,
           text);
  uint8_t sum = 0;
  for (const char *p = body; *p; p++) {
    sum ^= (uint8_t)*p;
  }
  const int n = snprintf(out, size, "$%s*%02X\r\n", body, sum);
  return (n > 0 && (size_t)n < size && n <= 82) ? (size_t)n : 0;
}

size_t status_build_id(char *out, size_t size, const char *firmware,
                       uint32_t uid, bool crystal) {
  char text[STATUS_TEXT_MAX + 8];
  snprintf(text, sizeof(text),
           "ID=ksjh/zqclock;PROTO=%d;FW=%s;UID=%08lX;CK=%d;HS=%c", STATUS_PROTO,
           firmware, (unsigned long)uid, ZQ_SYSCLK_MHZ, crystal ? 'X' : 'B');
  return status_sentence(out, size, STATUS_ID_TEXT_ID, text);
}

size_t status_build(char *out, size_t size, unsigned text_id,
                    const status_report_t *r) {
  char text[96];
  switch (text_id) {
  case STATUS_CHIP_TEXT_ID: {
    char tc[16] = "", vd[16] = "";
    if (r->chip.temp_valid)
      fmt_fixed(tc, sizeof(tc), r->chip.temp_degc_e2, 2);
    if (r->chip.vdd_valid)
      fmt_fixed(vd, sizeof(vd), r->chip.vdd_mv_e1, 1);
    snprintf(text, sizeof(text), "TC=%s;VD=%s", tc, vd);
    break;
  }
  case STATUS_MAIN_TEXT_ID: {
    // Time error in 0.1 ns, rounded half away from zero and limited
    // to the range a phase can have (+-0.5 s)
    int64_t d = (r->phase_ps >= 0 ? r->phase_ps + 50 : r->phase_ps - 50) / 100;
    if (d > 5000000000LL)
      d = 5000000000LL;
    if (d < -5000000000LL)
      d = -5000000000LL;
    const uint64_t a = (uint64_t)(d < 0 ? -d : d);
    char x[16];
    snprintf(x, sizeof(x), "%s%lu.%u", d < 0 ? "-" : "",
             (unsigned long)(a / 10u), (unsigned)(a % 10u));
    // Frequency limited to +-1e-3, far beyond any OCXO; keeps the
    // worst case within the 61 text characters
    int32_t ppt = r->freq_ppt;
    if (ppt > 999999999)
      ppt = 999999999;
    if (ppt < -999999999)
      ppt = -999999999;
    char f[16];
    fmt_fixed(f, sizeof(f), ppt, 3);
    snprintf(text, sizeof(text), "S=%c;X=%s;F=%s;P=%u;T=%u;C=%lu", r->state, x,
             f, r->pwm, r->tau_s, (unsigned long)r->second);
    break;
  }
  case STATUS_GNSS_TEXT_ID: {
    char v[8] = "";
    if (r->sats_view >= 0) {
      snprintf(v, sizeof(v), "%d", r->sats_view);
    }
    snprintf(text, sizeof(text), "N=%u;Q=%u;L=%lu;H=%lu;RF=%c;V=%s;EL=%d",
             r->sats, r->fix_quality, (unsigned long)r->locked_s,
             (unsigned long)r->holdover_s, r->ref == 'P' ? 'P' : 'G', v,
             r->efc_limit > 0   ? 1
             : r->efc_limit < 0 ? -1
                                : 0);
    break;
  }
  case STATUS_DIAG_TEXT_ID:
    snprintf(text, sizeof(text), "O=%lu;R=%lu;E=%lu;M=%lu;RC=%c;CF=%u",
             (unsigned long)r->outliers, (unsigned long)r->resyncs,
             (unsigned long)r->nmea_errors, (unsigned long)r->missing_pps,
             (r->reset_cause && strchr("PWSXLU", r->reset_cause))
                 ? r->reset_cause
                 : 'U',
             r->clock_failures > 9 ? 9u : (unsigned)r->clock_failures);
    break;
  case STATUS_SATS_TEXT_ID: {
    static const char letters[6] = {'G', 'R', 'E', 'C', 'J', 'I'};
    size_t n = 0;
    text[0] = '\0';
    for (int i = 0; i < 6; i++) {
      if (r->sys_view[i] <= 0 && r->sys_used[i] <= 0) {
        // not reported
        continue;
      }
      // Keys "S" + RINEX letter, unique across all status sentences
      const int u =
          r->sys_used[i] < 0 ? 0 : (r->sys_used[i] > 99 ? 99 : r->sys_used[i]);
      const int w =
          r->sys_view[i] < 0 ? 0 : (r->sys_view[i] > 99 ? 99 : r->sys_view[i]);
      n += (size_t)snprintf(text + n, sizeof(text) - n, "%sS%c=%d/%d",
                            n ? ";" : "", letters[i], u, w);
    }
    if (n == 0) {
      // nothing to report
      return 0;
    }
    break;
  }
  case STATUS_LINK_TEXT_ID:
    snprintf(text, sizeof(text), "B=%lu;BS=%u;HD=%lu;GO=%lu;HO=%lu",
             (unsigned long)r->gps_baud, r->baud_state > 2 ? 2u : r->baud_state,
             (unsigned long)r->host_drops, (unsigned long)r->gps_rx_overflows,
             (unsigned long)r->host_rx_overflows);
    break;
  case STATUS_CAL_TEXT_ID: {
    const char ks =
        (r->cal_state && strchr("VNCWF", r->cal_state)) ? r->cal_state : 'N';
    char k[16] = "", z[8] = "", kt[8] = "";
    if (ks == 'V') {
      // 1e-15 per step = 0.001 ppt per step
      fmt_fixed(k, sizeof(k), r->k_ppt_e3, 3);
      snprintf(z, sizeof(z), "%u", r->pwm0);
      snprintf(kt, sizeof(kt), "%u", r->cal_settle_s);
    }
    snprintf(text, sizeof(text), "KS=%c;K=%s;Z=%s;KT=%s;KE=%u;KN=%u;KF=%u", ks,
             k, z, kt, r->cal_error, (unsigned)r->cal_failures,
             (unsigned)CALIB_FORMAT);
    break;
  }
  case STATUS_QERR_TEXT_ID:
    snprintf(text, sizeof(text), "QS=%d;QE=%ld;QC=%lu;QA=%lu", r->qerr_sign,
             (long)r->qerr_last_ps, (unsigned long)r->qerr_corrected,
             (unsigned long)r->qerr_alarms);
    break;
  default:
    return 0;
  }
  return status_sentence(out, size, text_id, text);
}

char status_query(const char *line) {
  char buf[STATUS_SENTENCE_MAX];
  if (strlen(line) >= sizeof(buf))
    return 0;
  strcpy(buf, line);
  nmea_sentence_t s;
  if (nmea_split(buf, &s) != NMEA_OK || s.count != 2)
    return 0;
  // ttZQQ
  const char *a = s.field[0];
  if (strlen(a) != 5 || memcmp(a + 2, "ZQQ", 3) != 0)
    return 0;
  if (strcmp(s.field[1], "TXT") == 0)
    return 'T';
  if (strcmp(s.field[1], "CFG") == 0)
    return 'C';
  if (strcmp(s.field[1], "CAL") == 0)
    return 'K';
  return 0;
}

bool status_is_id_query(const char *line) { return status_query(line) == 'T'; }

size_t status_build_reply(char *out, size_t size, const char *word,
                          const char *key, const char *value) {
  char text[STATUS_TEXT_MAX + 1];
  snprintf(text, sizeof(text), "CMD=%s;%s=%s", word, key, value);
  return status_sentence(out, size, STATUS_REPLY_TEXT_ID, text);
}

size_t status_build_settings(char *out, size_t size, unsigned part,
                             const settings_t *s) {
  char text[STATUS_TEXT_MAX + 1];
  if (part == 1) {
    char pf[8];
    if (s->pps_format == PPS_FORMAT_IRIG_H) {
      snprintf(pf, sizeof(pf), "IRIGH");
    } else {
      snprintf(pf, sizeof(pf), "%u", settings_pps_width_ms(s->pps_format));
    }
    char po[12];
    // ns, one decimal
    fmt_fixed(po, sizeof(po), s->pps_offset_ps / SETTINGS_PPS_OFFSET_STEP_PS,
              1);
    snprintf(text, sizeof(text), "UO=%d;DF=%s;CT=%u;PO=%s;PF=%s",
             s->utc_offset_h, settings_date_name(s->date_format), s->contrast,
             po, pf);
  } else {
    snprintf(text, sizeof(text), "TM=%u;GB=%lu;SO=%u;QM=%s;RM=%s;GT=%s",
             s->tau_max_s, (unsigned long)s->gps_baud,
             s->status_output ? 1u : 0u,
             s->qerr_mode == QERR_MODE_OFF ? "OFF" : "AUTO",
             s->ref_mode == REF_PPS ? "PPS" : "GNSS",
             s->gnss_tx == GNSS_TX_OFF ? "LISTEN" : "AUTO");
  }
  return status_sentence_part(out, size, 2, part, STATUS_SETTINGS_TEXT_ID,
                              text);
}
