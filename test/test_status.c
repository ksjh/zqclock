#include "core/clock.h"
#include "core/host_filter.h"
#include "core/nmea.h"
#include "core/status_nmea.h"
#include "test.h"

#include <stdint.h>

// Every sentence must pass our own NMEA validation and respect the limits
static void check_sentence(const char *s, size_t n, unsigned id) {
  CHECK(n > 0 && n <= 82);
  CHECK_EQ_INT(strlen(s), n);
  CHECK(n >= 2 && s[n - 2] == '\r' && s[n - 1] == '\n');
  char buf[STATUS_SENTENCE_MAX];
  strcpy(buf, s);
  nmea_sentence_t t;
  CHECK_EQ_INT(nmea_split(buf, &t), NMEA_OK);
  CHECK(nmea_is_type(&t, "TXT"));
  CHECK_EQ_STR(t.field[0], "ZQTXT");
  CHECK_EQ_INT(t.count, 5);
  char idstr[4];
  snprintf(idstr, sizeof(idstr), "%02u", id);
  CHECK_EQ_STR(t.field[3], idstr);
  CHECK(strlen(t.field[4]) <= STATUS_TEXT_MAX);
}

// Feeds a string through the filter; returns forwarded bytes and the last query
static size_t filter_feed(host_filter_t *f, const char *in, size_t in_len,
                          uint32_t t, char *fwd, char *query) {
  size_t n = 0;
  query[0] = '\0';
  for (size_t i = 0; i < in_len; i++) {
    char out[HOST_FILTER_LINE_MAX + 1];
    const char *q;
    const size_t k = host_filter_byte(f, in[i], t, out, &q);
    memcpy(fwd + n, out, k);
    n += k;
    if (q)
      strcpy(query, q);
  }
  return n;
}

int main(void) {
  char s[STATUS_SENTENCE_MAX];
  size_t n;

  // Identification
  n = status_build_id(s, sizeof(s), "1.0-dev", 0x3A7F21C4u, false);
  printf("%s", s);
  check_sentence(s, n, 90);
  CHECK(strstr(s, "ID=ksjh/zqclock;PROTO=1;FW=1.0-dev;UID=3A7F21C4;CK=") !=
        NULL);
  CHECK(strstr(s, ZQ_SYSCLK_MHZ == 70 ? ";CK=70;HS=B*" : ";CK=100;HS=B*") !=
        NULL);
  n = status_build_id(s, sizeof(s), "1.0-dev", 0x3A7F21C4u, true);
  check_sentence(s, n, 90);
  CHECK(strstr(s, ";HS=X*") != NULL);

  // Typical status
  status_report_t r = {'L',
                       12345,
                       -1234,
                       50012,
                       300,
                       12,
                       23,
                       1,
                       3600,
                       0,
                       3,
                       0,
                       7,
                       42,
                       'P',
                       0,
                       0,
                       0,
                       0,
                       {0},
                       {0},
                       86400,
                       -1,
                       38400,
                       0,
                       5,
                       0,
                       1,
                       'N',
                       0,
                       0,
                       0,
                       0,
                       0,
                       'W',
                       2,
                       {true, true, 3127, 33014}};
  n = status_build(s, sizeof(s), 91, &r);
  printf("%s", s);
  check_sentence(s, n, 91);
  CHECK(strstr(s, "S=L;X=12.3;F=-1.234;P=50012;T=300;C=86400*") != NULL);

  // X rounding in 0.1 ns, half away from zero, with sign below 1 ns
  const struct {
    int64_t ps;
    const char *x;
  } xr[] = {
      {0, "X=0.0;"},        {49, "X=0.0;"},        {50, "X=0.1;"},
      {-49, "X=0.0;"},      {-50, "X=-0.1;"},      {-450, "X=-0.5;"},
      {999949, "X=999.9;"}, {999950, "X=1000.0;"}, {-12345, "X=-12.3;"},
  };
  for (size_t i = 0; i < sizeof(xr) / sizeof(xr[0]); i++) {
    r.phase_ps = xr[i].ps;
    status_build(s, sizeof(s), 91, &r);
    CHECK(strstr(s, xr[i].x) != NULL);
  }
  r.phase_ps = 12345;
  n = status_build(s, sizeof(s), 92, &r);
  printf("%s", s);
  check_sentence(s, n, 92);
  CHECK(strstr(s, ";RF=P;V=23;EL=-1*") != NULL);
  n = status_build(s, sizeof(s), 93, &r);
  printf("%s", s);
  check_sentence(s, n, 93);
  CHECK(strstr(s, ",93,O=3;R=0;E=7;M=42;RC=W;CF=2*") != NULL);
  // not set
  r.reset_cause = 0;
  status_build(s, sizeof(s), 93, &r);
  CHECK(strstr(s, ";RC=U;CF=2*") != NULL);
  r.reset_cause = 'W';
  n = status_build(s, sizeof(s), 96, &r);
  printf("%s", s);
  check_sentence(s, n, 96);
  CHECK(strstr(s, ",96,B=38400;BS=0;HD=5;GO=0;HO=1*") != NULL);
  r.qerr_sign = -1;
  r.qerr_last_ps = -10521;
  r.qerr_corrected = 3600;
  r.qerr_alarms = 0;
  n = status_build(s, sizeof(s), 94, &r);
  printf("%s", s);
  check_sentence(s, n, 94);
  CHECK(strstr(s, ",94,QS=-1;QE=-10521;QC=3600;QA=0*") != NULL);

  // 97: calibration; K, Z and KT only with a valid calibration
  // 89: chip temperature and supply voltage, empty if not available
  n = status_build(s, sizeof(s), 89, &r);
  printf("%s", s);
  check_sentence(s, n, 89);
  CHECK(strstr(s, ",89,TC=31.27;VD=3301.4*") != NULL);
  r.chip.temp_valid = false;
  status_build(s, sizeof(s), 89, &r);
  CHECK(strstr(s, ",89,TC=;VD=3301.4*") != NULL);
  r.chip.vdd_valid = false;
  n = status_build(s, sizeof(s), 89, &r);
  check_sentence(s, n, 89);
  CHECK(strstr(s, ",89,TC=;VD=*") != NULL);

  r.cal_state = 'V';
  r.k_ppt_e3 = 10234;
  r.pwm0 = 50012;
  r.cal_settle_s = 20;
  r.cal_error = 0;
  r.cal_failures = 0;
  n = status_build(s, sizeof(s), 97, &r);
  printf("%s", s);
  check_sentence(s, n, 97);
  CHECK(strstr(s, ",97,KS=V;K=10.234;Z=50012;KT=20;KE=0;KN=0;KF=1*") != NULL);
  r.k_ppt_e3 = -1520;
  status_build(s, sizeof(s), 97, &r);
  CHECK(strstr(s, ",97,KS=V;K=-1.520;") != NULL);
  r.cal_state = 'W';
  r.cal_error = 5;
  r.cal_failures = 2;
  n = status_build(s, sizeof(s), 97, &r);
  printf("%s", s);
  check_sentence(s, n, 97);
  CHECK(strstr(s, ",97,KS=W;K=;Z=;KT=;KE=5;KN=2;KF=1*") != NULL);
  // not set: no calibration
  r.cal_state = 0;
  status_build(s, sizeof(s), 97, &r);
  CHECK(strstr(s, ",97,KS=N;K=;Z=;KT=;KE=5;KN=2;KF=1*") != NULL);

  // 95: only reported constellations; nothing at all -> no sentence
  for (int i = 0; i < 6; i++)
    r.sys_used[i] = r.sys_view[i] = -1;
  CHECK_EQ_INT(status_build(s, sizeof(s), 95, &r), 0);
  r.sys_used[0] = 9;
  r.sys_view[0] = 12;
  r.sys_used[3] = 12;
  r.sys_view[3] = 18;
  // in view, no GSA
  r.sys_used[2] = -1;
  r.sys_view[2] = 3;
  n = status_build(s, sizeof(s), 95, &r);
  printf("%s", s);
  check_sentence(s, n, 95);
  CHECK(strstr(s, ",95,SG=9/12;SE=0/3;SC=12/18*") != NULL);

  // Worst case: every value at its widest, still within 61 text characters
  status_report_t w = {'H',
                       -500000000000LL,
                       INT32_MIN,
                       65535,
                       65535,
                       255,
                       32767,
                       255,
                       UINT32_MAX,
                       UINT32_MAX,
                       UINT32_MAX,
                       UINT32_MAX,
                       UINT32_MAX,
                       UINT32_MAX,
                       'G',
                       -1,
                       INT32_MIN,
                       UINT32_MAX,
                       UINT32_MAX,
                       {9999, 9999, 9999, 9999, 9999, 9999},
                       {9999, 9999, 9999, 9999, 9999, 9999},
                       UINT32_MAX,
                       -1,
                       115200,
                       2,
                       UINT32_MAX,
                       UINT32_MAX,
                       UINT32_MAX,
                       'V',
                       INT32_MIN,
                       65535,
                       65535,
                       255,
                       65535,
                       'W',
                       255,
                       {true, true, INT32_MIN, INT32_MIN}};
  n = status_build(s, sizeof(s), 89, &w);
  check_sentence(s, n, 89);
  for (unsigned id = 91; id <= 97; id++) {
    n = status_build(s, sizeof(s), id, &w);
    check_sentence(s, n, id);
  }
  // The worst case of 97 (with the failure counter at its maximum)
  n = status_build(s, sizeof(s), 97, &w);
  CHECK(strstr(s, ",97,KS=V;K=-2147483.648;Z=65535;KT=65535;KE=255;KN=65535;"
                  "KF=1*") != NULL);
  // The worst case of 93 is exactly at the limit; CF is limited to 9
  n = status_build(s, sizeof(s), 93, &w);
  CHECK(strstr(s, ";RC=W;CF=9*") != NULL);
  // Phase beyond the 9-digit range is clamped
  // The worst case of 91 is exactly at the limit
  n = status_build(s, sizeof(s), 91, &w);
  CHECK(strstr(s, ",91,S=H;X=-500000000.0;F=-999999.999;P=65535;T=65535;C="
                  "4294967295*") != NULL);
  // Phase beyond +-0.5 s and frequency beyond +-1e-3 are clamped
  w.phase_ps = INT64_MAX / 2;
  w.freq_ppt = INT32_MAX;
  n = status_build(s, sizeof(s), 91, &w);
  CHECK(strstr(s, "X=500000000.0;F=999999.999;") != NULL);

  // Text rules: too long, reserved characters
  char long_text[70];
  memset(long_text, 'A', 62);
  long_text[62] = '\0';
  CHECK_EQ_INT(status_sentence(s, sizeof(s), 91, long_text), 0);
  long_text[61] = '\0';
  CHECK(status_sentence(s, sizeof(s), 91, long_text) > 0);
  CHECK_EQ_INT(status_sentence(s, sizeof(s), 91, "A,B"), 0);
  CHECK_EQ_INT(status_sentence(s, sizeof(s), 91, "A*B"), 0);
  CHECK_EQ_INT(status_sentence(s, sizeof(s), 0, "A"), 0);
  CHECK_EQ_INT(status_sentence(s, sizeof(s), 100, "A"), 0);

  // Query recognition ("$CCZQQ,TXT" checksum computed here: C^C^Z^Q^Q^,^T^X^T)
  uint8_t sum = 0;
  for (const char *p = "CCZQQ,TXT"; *p; p++)
    sum ^= (uint8_t)*p;
  char q[32];
  snprintf(q, sizeof(q), "$CCZQQ,TXT*%02X", sum);
  CHECK(status_is_id_query(q));
  CHECK(!status_is_id_query("$CCZQQ,TXT*00"));
  CHECK(!status_is_id_query("$CCGPQ,GGA*2B"));

  // Filter: ordinary NMEA and binary data pass unchanged and in order
  host_filter_t f;
  host_filter_init(&f);
  char fwd[256], query[128];
  const char nmea[] = "$PUBX,40,GLL,0,0,0,0*5C\r\n";
  n = filter_feed(&f, nmea, sizeof(nmea) - 1, 0, fwd, query);
  CHECK_EQ_INT(n, sizeof(nmea) - 1);
  CHECK(memcmp(fwd, nmea, n) == 0);
  CHECK_EQ_STR(query, "");

  const char ubx[] = {(char)0xB5, 0x62, 0x06, 0x08, '$', 0x00, 0x01, 0x00};
  n = filter_feed(&f, ubx, sizeof(ubx), 0, fwd, query);
  // '$' and the following bytes are held: "$\0\x01\0" is 4 bytes, still a
  // possible prefix? byte 1 and 2 are wildcards, byte 3 (0x00) != 'Z' ->
  // released at the 4th byte
  CHECK_EQ_INT(n, sizeof(ubx));
  CHECK(memcmp(fwd, ubx, n) == 0);

  // '$' at the very end of a binary frame: held, released after the timeout
  const char tail[] = {0x01, '$', 0x02};
  n = filter_feed(&f, tail, sizeof(tail), 100, fwd, query);
  CHECK_EQ_INT(n, 1);
  char out[HOST_FILTER_LINE_MAX + 1];
  CHECK_EQ_INT(host_filter_poll(&f, 110, out), 0);
  CHECK_EQ_INT(host_filter_poll(&f, 121, out), 2);
  CHECK(out[0] == '$' && out[1] == 0x02);

  // Query is captured and not forwarded; surrounding traffic passes
  char mixed[128];
  snprintf(mixed, sizeof(mixed), "AB%s\r\nCD", q);
  n = filter_feed(&f, mixed, strlen(mixed), 200, fwd, query);
  CHECK_EQ_INT(n, 4);
  CHECK(memcmp(fwd, "ABCD", 4) == 0);
  CHECK_EQ_STR(query, q);
  CHECK(status_is_id_query(query));

  // A stray '$' or a line cut off right before does not take the query along
  static const char *const before[] = {"$", "$$", "$CCZ", "$ZQCMD,SET,C"};
  for (unsigned i = 0; i < sizeof(before) / sizeof(before[0]); i++) {
    snprintf(mixed, sizeof(mixed), "%s%s\r\n", before[i], q);
    n = filter_feed(&f, mixed, strlen(mixed), 300, fwd, query);
    CHECK_EQ_INT(n, strlen(before[i]));
    CHECK(memcmp(fwd, before[i], n) == 0);
    CHECK_EQ_STR(query, q);
  }

  // Settings query $CCZQQ,CFG and a command line are captured as well
  sum = 0;
  for (const char *p = "CCZQQ,CFG"; *p; p++)
    sum ^= (uint8_t)*p;
  snprintf(q, sizeof(q), "$CCZQQ,CFG*%02X", sum);
  CHECK_EQ_INT(status_query(q), 'C');
  CHECK(!status_is_id_query(q));
  CHECK_EQ_INT(status_query("$CCZQQ,XYZ*00"), 0);
  // checksum is checked later, not by the filter
  const char cmd[] = "$ZQCMD,LOOP,MANUAL*00\r\n";
  n = filter_feed(&f, cmd, sizeof(cmd) - 1, 300, fwd, query);
  CHECK_EQ_INT(n, 0);
  CHECK_EQ_STR(query, "$ZQCMD,LOOP,MANUAL*00");
  // A receiver command sharing only "$ZQ" is not ours: "$ZQCMX" passes
  const char other[] = "$ZQCMX,1*00\r\n";
  n = filter_feed(&f, other, sizeof(other) - 1, 400, fwd, query);
  CHECK_EQ_INT(n, sizeof(other) - 1);
  CHECK_EQ_STR(query, "");

  // 98: command replies
  n = status_build_reply(s, sizeof(s), "EFC", "OK", "1");
  check_sentence(s, n, 98);
  CHECK(strstr(s, "$ZQTXT,01,01,98,CMD=EFC;OK=1*") == s);
  // longest
  n = status_build_reply(s, sizeof(s), "WWWWWWWW", "ERR", "CHECKSUM");
  check_sentence(s, n, 98);
  n = status_build_reply(s, sizeof(s), "RECAL", "CONF", "0A1F");
  CHECK(strstr(s, ",98,CMD=RECAL;CONF=0A1F*") != NULL);

  // 99: settings in two parts
  settings_t st;
  settings_defaults(&st);
  n = status_build_settings(s, sizeof(s), 1, &st);
  printf("%s", s);
  CHECK(strstr(s, "$ZQTXT,02,01,99,UO=0;DF=") == s);
  CHECK(strstr(s, ";CT=80;PO=0.0;PF=100*") != NULL);
  n = status_build_settings(s, sizeof(s), 2, &st);
  printf("%s", s);
  CHECK(
      strstr(s,
             "$ZQTXT,02,02,99,TM=300;GB=9600;SO=1;QM=AUTO;RM=GNSS;GT=AUTO*") ==
      s);
  // Our own NMEA validation accepts the multi-part framing
  {
    char buf2[STATUS_SENTENCE_MAX];
    strcpy(buf2, s);
    nmea_sentence_t t;
    CHECK_EQ_INT(nmea_split(buf2, &t), NMEA_OK);
    CHECK_EQ_STR(t.field[1], "02");
    CHECK_EQ_STR(t.field[2], "02");
    CHECK_EQ_STR(t.field[3], "99");
  }
  // Worst case of both parts within the text limit
  st.utc_offset_h = -14;
  st.date_format = 0;
  st.contrast = 100;
  st.pps_offset_ps = -SETTINGS_PPS_OFFSET_MAX_PS;
  st.pps_format = PPS_FORMAT_IRIG_H;
  st.tau_max_s = 65535;
  st.gps_baud = 4294967295u;
  st.qerr_mode = QERR_MODE_AUTO;
  st.ref_mode = REF_GNSS;
  st.gnss_tx = GNSS_TX_OFF;
  for (unsigned part = 1; part <= 2; part++) {
    n = status_build_settings(s, sizeof(s), part, &st);
    CHECK(n > 0);
    char buf2[STATUS_SENTENCE_MAX];
    strcpy(buf2, s);
    nmea_sentence_t t;
    CHECK_EQ_INT(nmea_split(buf2, &t), NMEA_OK);
    CHECK(strlen(t.field[4]) <= STATUS_TEXT_MAX);
  }
  n = status_build_settings(s, sizeof(s), 1, &st);
  CHECK(strstr(s, "UO=-14;DF=dd/mm/yy;CT=100;PO=-99999.9;PF=IRIGH*") != NULL);
  // part beyond total
  CHECK_EQ_INT(status_sentence_part(s, sizeof(s), 2, 3, 99, "A"), 0);

  // The calibration query
  {
    char q[32];
    snprintf(q, sizeof(q), "$GPZQQ,CAL*%02X",
             'G' ^ 'P' ^ 'Z' ^ 'Q' ^ 'Q' ^ ',' ^ 'C' ^ 'A' ^ 'L');
    CHECK_EQ_INT(status_query(q), 'K');
    CHECK_EQ_INT(status_query("$GPZQQ,CAL*00"), 0);
  }

  // Round trip: what sentence 99 reports, settings_set() takes back,
  // for every value of every enumerated setting and the range limits
  {
    settings_t base;
    settings_defaults(&base);
    settings_t variants[40];
    size_t nv = 0;
    for (int i = 0; i < 6; i++) {
      variants[nv] = base;
      variants[nv++].date_format = (uint8_t)i;
    }
    for (int i = 0; i <= PPS_FORMAT_500MS; i++) {
      variants[nv] = base;
      variants[nv++].pps_format = (uint8_t)i;
    }
    for (int i = 0; i < 7; i++) {
      variants[nv] = base;
      variants[nv++].tau_max_s = settings_tau_values[i];
    }
    for (int i = 0; i < 5; i++) {
      variants[nv] = base;
      variants[nv++].gps_baud = settings_baud_values[i];
    }
    variants[nv] = base;
    variants[nv].utc_offset_h = -14;
    variants[nv].pps_offset_ps = -SETTINGS_PPS_OFFSET_MAX_PS;
    variants[nv++].contrast = 0;
    variants[nv] = base;
    variants[nv].utc_offset_h = 14;
    variants[nv].pps_offset_ps = SETTINGS_PPS_OFFSET_MAX_PS;
    variants[nv++].contrast = 100;
    static const int32_t po[] = {-500, 500, -452600, 452600, 100, -99999800};
    for (int i = 0; i < 6; i++) {
      variants[nv] = base;
      variants[nv++].pps_offset_ps = po[i];
    }
    variants[nv] = base;
    variants[nv].status_output = 0;
    variants[nv].qerr_mode = QERR_MODE_OFF;
    variants[nv].ref_mode = REF_PPS;
    variants[nv++].gnss_tx = GNSS_TX_OFF;
    for (size_t v = 0; v < nv; v++) {
      settings_t back;
      settings_defaults(&back);
      // differs from every variant's value
      back.utc_offset_h = 5;
      for (unsigned part = 1; part <= 2; part++) {
        char line[STATUS_SENTENCE_MAX];
        CHECK(status_build_settings(line, sizeof(line), part, &variants[v]) >
              0);
        // text between the 4th comma and '*', as key=value;...
        const char *p = line;
        for (int k = 0; k < 4; k++)
          p = strchr(p, ',') + 1;
        char text[80];
        const size_t len = (size_t)(strchr(p, '*') - p);
        memcpy(text, p, len);
        text[len] = '\0';
        for (char *item = strtok(text, ";"); item; item = strtok(NULL, ";")) {
          char *eq = strchr(item, '=');
          CHECK(eq != NULL);
          *eq = '\0';
          CHECK_EQ_INT(settings_set(&back, item, eq + 1), SETTINGS_SET_OK);
        }
      }
      if (!settings_user_equal(&back, &variants[v])) {
        fprintf(stderr, "settings variant %zu does not survive sentence 99\n",
                v);
        test_failures++;
      }
    }
  }

  return TEST_RESULT();
}
