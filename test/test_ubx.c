#include "core/gnss_demux.h"
#include "core/ubx.h"
#include "test.h"

// Feeds bytes; counts events and keeps the last line / frame
static int lines, frames;
static char last_line[GNSS_LINE_MAX];
static ubx_parser_t last_frame;

static void feed(gnss_demux_t *d, const uint8_t *b, size_t n) {
  for (size_t i = 0; i < n; i++) {
    const demux_event_t e = gnss_demux_byte(d, b[i]);
    if (e == DEMUX_LINE) {
      lines++;
      strcpy(last_line, d->line);
    } else if (e == DEMUX_UBX) {
      frames++;
      last_frame = d->ubx;
    }
  }
}

static void feed_str(gnss_demux_t *d, const char *s) {
  feed(d, (const uint8_t *)s, strlen(s));
}

int main(void) {
  uint8_t buf[64];
  size_t n;

  // Known frame: MON-VER poll is B5 62 0A 04 00 00 0E 34
  n = ubx_build_poll_mon_ver(buf, sizeof(buf));
  CHECK_EQ_INT(n, 8);
  const uint8_t monver[] = {0xB5, 0x62, 0x0A, 0x04, 0x00, 0x00, 0x0E, 0x34};
  CHECK(memcmp(buf, monver, 8) == 0);

  // CFG-MSG enabling TIM-TP: B5 62 06 01 03 00 0D 01 01 19 69
  n = ubx_build_enable_tim_tp_m8(buf, sizeof(buf));
  const uint8_t cfgmsg[] = {0xB5, 0x62, 0x06, 0x01, 0x03, 0x00,
                            0x0D, 0x01, 0x01, 0x19, 0x69};
  CHECK_EQ_INT(n, sizeof(cfgmsg));
  CHECK(memcmp(buf, cfgmsg, n) == 0);

  // CFG-VALSET with key 0x2091017E, value 1
  n = ubx_build_enable_tim_tp_valset(buf, sizeof(buf));
  CHECK_EQ_INT(n, 17);
  CHECK(buf[2] == 0x06 && buf[3] == 0x8A && buf[4] == 9);
  CHECK(buf[10] == 0x7E && buf[11] == 0x01 && buf[12] == 0x91 &&
        buf[13] == 0x20 && buf[14] == 1);

  // CFG-PRT UART1 115200 8N1, in UBX+NMEA+RTCM, out UBX+NMEA: the frame
  // commonly given for u-blox 6/7/8, checksum C0 7E
  n = ubx_build_set_baud_prt(buf, sizeof(buf), 115200);
  const uint8_t prt[] = {0xB5, 0x62, 0x06, 0x00, 0x14, 0x00, 0x01,
                         0x00, 0x00, 0x00, 0xD0, 0x08, 0x00, 0x00,
                         0x00, 0xC2, 0x01, 0x00, 0x07, 0x00, 0x03,
                         0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0x7E};
  CHECK_EQ_INT(n, sizeof(prt));
  CHECK(memcmp(buf, prt, n) == 0);

  // CFG-VALSET CFG-UART1-BAUDRATE (0x40520001) = 38400 (0x9600)
  n = ubx_build_set_baud_valset(buf, sizeof(buf), 38400);
  CHECK_EQ_INT(n, 20);
  CHECK(buf[2] == 0x06 && buf[3] == 0x8A && buf[4] == 12 && buf[7] == 0x01);
  CHECK(buf[10] == 0x01 && buf[11] == 0x00 && buf[12] == 0x52 &&
        buf[13] == 0x40);
  CHECK(buf[14] == 0x00 && buf[15] == 0x96 && buf[16] == 0x00 &&
        buf[17] == 0x00);

  // Real TIM-TP from a NEO-M8T (time-nuts, May 2018): qErr -10521 ps, week 2002
  const uint8_t tp_payload[16] = {0xf0, 0xfb, 0x55, 0x09, 0x00, 0x00,
                                  0x00, 0x00, 0xe7, 0xd6, 0xff, 0xff,
                                  0xd2, 0x07, 0x0a, 0x00};
  uint8_t tp[32];
  const size_t tp_len =
      ubx_build(tp, sizeof(tp), UBX_CLASS_TIM, UBX_ID_TIM_TP, tp_payload, 16);

  // Interleaved stream: NMEA, TIM-TP, NMEA
  gnss_demux_t d;
  gnss_demux_init(&d);
  feed_str(&d, "$GNGGA,000000.000,,,,,0,00,25.5,,,,,,*7A\r\n");
  CHECK(gnss_demux_idle(&d));
  feed(&d, tp, tp_len - 1);
  // inside the frame: no insertion here
  CHECK(!gnss_demux_idle(&d));
  feed(&d, tp + tp_len - 1, 1);
  CHECK(gnss_demux_idle(&d));
  feed_str(&d, "$GPTXT,01,01,02,HW UBX-G60xx 00040007*72\r\n");
  CHECK_EQ_INT(lines, 2);
  CHECK_EQ_INT(frames, 1);
  CHECK_EQ_STR(last_line, "$GPTXT,01,01,02,HW UBX-G60xx 00040007*72");

  ubx_tim_tp_t t;
  CHECK(ubx_decode_tim_tp(&last_frame, &t));
  CHECK_EQ_INT(t.tow_ms, 156630000);
  CHECK_EQ_INT(t.qerr_ps, -10521);
  CHECK_EQ_INT(t.week, 2002);
  CHECK(t.qerr_valid);

  // qErrInvalid (flags bit 4)
  uint8_t p2[16];
  memcpy(p2, tp_payload, 16);
  p2[14] = 0x1a;
  n = ubx_build(buf, sizeof(buf), UBX_CLASS_TIM, UBX_ID_TIM_TP, p2, 16);
  feed(&d, buf, n);
  CHECK(ubx_decode_tim_tp(&last_frame, &t) && !t.qerr_valid);

  // A frame whose payload contains '\n' and '$' does not produce lines
  const uint8_t tricky_payload[4] = {'$', '\n', 'G', '\n'};
  n = ubx_build(buf, sizeof(buf), 0x01, 0x02, tricky_payload, 4);
  lines = frames = 0;
  feed(&d, buf, n);
  CHECK_EQ_INT(lines, 0);
  CHECK_EQ_INT(frames, 1);

  // Corrupted checksum: no frame, stream resynchronises on the next line
  n = ubx_build(buf, sizeof(buf), UBX_CLASS_TIM, UBX_ID_TIM_TP, tp_payload, 16);
  buf[n - 1] ^= 0xFF;
  lines = frames = 0;
  feed(&d, buf, n);
  feed_str(&d, "$GNGGA,000000.000,,,,,0,00,25.5,,,,,,*7A\r\n");
  CHECK_EQ_INT(frames, 0);
  CHECK_EQ_INT(lines, 1);
  CHECK_EQ_INT(d.ubx_errors, 1);

  // UBX frame interrupting a broken NMEA line: line dropped, frame kept
  lines = frames = 0;
  feed_str(&d, "$GNGGA,0000");
  feed(&d, tp, tp_len);
  feed_str(&d, "$GPTXT,01,01,02,HW UBX-G60xx 00040007*72\r\n");
  CHECK_EQ_INT(frames, 1);
  CHECK_EQ_INT(lines, 1);

  // Oversized frame (200 bytes payload): skipped, stays in sync
  uint8_t big[UBX_PAYLOAD_MAX + 9];
  uint8_t big_payload[UBX_PAYLOAD_MAX + 1];
  memset(big_payload, 0x42, sizeof(big_payload));
  n = ubx_build(big, sizeof(big), 0x01, 0x07, big_payload, sizeof(big_payload));
  lines = frames = 0;
  feed(&d, big, n);
  feed(&d, tp, tp_len);
  // only the TIM-TP
  CHECK_EQ_INT(frames, 1);

  // MON-VER with timing firmware extension
  uint8_t mv[100];
  memset(mv, 0, sizeof(mv));
  memcpy(mv, "ROM CORE 3.01 (107888)", 22);
  memcpy(mv + 30, "00080000", 8);
  memcpy(mv + 40, "FWVER=TIM 1.10", 14);
  memcpy(mv + 70, "PROTVER=22.00", 13);
  uint8_t frame[120];
  n = ubx_build(frame, sizeof(frame), UBX_CLASS_MON, UBX_ID_MON_VER, mv, 100);
  feed(&d, frame, n);
  CHECK(ubx_mon_ver_is_timing(&last_frame));
  memcpy(mv + 40, "FWVER=SPG 3.01", 14);
  n = ubx_build(frame, sizeof(frame), UBX_CLASS_MON, UBX_ID_MON_VER, mv, 100);
  feed(&d, frame, n);
  CHECK(!ubx_mon_ver_is_timing(&last_frame));
  CHECK(ubx_shows_ublox(&last_frame));

  // From M8 on a MON-VER reply has more extensions (here 8, 280 bytes)
  uint8_t mv_long[280];
  memset(mv_long, 0, sizeof(mv_long));
  memcpy(mv_long, mv, 40);
  memcpy(mv_long + 220, "FWVER=TIM 1.10", 14);
  uint8_t frame_long[288];
  n = ubx_build(frame_long, sizeof(frame_long), UBX_CLASS_MON, UBX_ID_MON_VER,
                mv_long, sizeof(mv_long));
  CHECK_EQ_INT(n, sizeof(frame_long));
  frames = 0;
  feed(&d, frame_long, n);
  CHECK_EQ_INT(frames, 1);
  CHECK(ubx_shows_ublox(&last_frame));
  CHECK(ubx_mon_ver_is_timing(&last_frame));

  // An ATGM336H answers the UBX probes, too (recorded): NAK for MON-VER, ACK
  // for CFG-MSG, NAK for CFG-VALSET. That does not make it a u-blox.
  {
    static const uint8_t replies[3][10] = {
        {0xB5, 0x62, 0x05, 0x00, 0x02, 0x00, 0x0A, 0x04, 0x15, 0x3E},
        {0xB5, 0x62, 0x05, 0x01, 0x02, 0x00, 0x06, 0x01, 0x0F, 0x38},
        {0xB5, 0x62, 0x05, 0x00, 0x02, 0x00, 0x06, 0x8A, 0x97, 0xBC}};
    for (int i = 0; i < 3; i++) {
      frames = 0;
      feed(&d, replies[i], sizeof(replies[i]));
      CHECK_EQ_INT(frames, 1);
      CHECK(!ubx_shows_ublox(&last_frame));
    }
  }

  // CASIC frames (ATGM336H / AT6558): skipped whole, the sentence that
  // follows directly (no line break in between) is kept
  {
    // CFG-MSG "TIM-TP off" as sent to the module
    // (inindev/gpsdo-fw:doc/AT6558-commands.md)
    static const uint8_t cfg_msg[] = {0xBA, 0xCE, 0x04, 0x00, 0x06, 0x01, 0x02,
                                      0x00, 0x00, 0x00, 0x06, 0x00, 0x06, 0x01};
    // TIM-TP, 24-byte payload with '\n', '\r', '$' and 0xB5 0x62 in it
    uint8_t tim[2 + 2 + 2 + 24 + 4] = {0xBA, 0xCE, 24, 0, 0x02, 0x00};
    static const uint8_t payload[24] = {
        0x10, 0x27, 0x0A, 0x00, 0,    0,    0,    0,    '$',  0x0A, 0x0D, 0xB5,
        0x62, 0x40, 0x41, 0x0A, 0x90, 0x09, 0x10, 0x03, 0x07, 0x01, 0,    0};
    memcpy(tim + 6, payload, 24);
    // id, class, length
    uint32_t ck = (0x00u << 24) + (0x02u << 16) + 24u;
    for (int w = 0; w < 6; w++) {
      ck += (uint32_t)payload[4 * w] | (uint32_t)payload[4 * w + 1] << 8 |
            (uint32_t)payload[4 * w + 2] << 16 |
            (uint32_t)payload[4 * w + 3] << 24;
    }
    for (int b = 0; b < 4; b++)
      tim[30 + b] = (uint8_t)(ck >> (8 * b));

    gnss_demux_t c;
    gnss_demux_init(&c);
    lines = frames = 0;
    feed(&c, tim, sizeof(tim) - 1);
    // no own sentence inside the frame
    CHECK(!gnss_demux_idle(&c));
    feed(&c, tim + sizeof(tim) - 1, 1);
    CHECK(gnss_demux_idle(&c));
    feed_str(&c, "$GNGGA,000000.000,,,,,0,00,25.5,,,,,,*7A\r\n");
    CHECK_EQ_INT(lines, 1);
    CHECK_EQ_STR(last_line, "$GNGGA,000000.000,,,,,0,00,25.5,,,,,,*7A");
    CHECK_EQ_INT(frames, 0);
    CHECK_EQ_INT(c.casic_frames, 1);
    CHECK_EQ_INT(c.ubx_errors, 0);

    // Behind the line end of a sentence, and twice in a row
    feed(&c, cfg_msg, sizeof(cfg_msg));
    feed(&c, tim, sizeof(tim));
    feed_str(&c, "$GNRMC,000001.000,V,,,,,,,,,,N,V*2D\r\n");
    CHECK_EQ_INT(lines, 2);
    CHECK_EQ_STR(last_line, "$GNRMC,000001.000,V,,,,,,,,,,N,V*2D");
    CHECK_EQ_INT(c.casic_frames, 3);

    // Unknown binary bytes in front of a sentence: the line starts at '$'
    static const uint8_t junk[] = {0x01, 0x7F, 'x', 0x00};
    feed(&c, junk, sizeof(junk));
    feed_str(&c, "$GNGGA,000000.000,,,,,0,00,25.5,,,,,,*7A\r\n");
    CHECK_EQ_INT(lines, 3);
    CHECK_EQ_STR(last_line, "$GNGGA,000000.000,,,,,0,00,25.5,,,,,,*7A");

    // A length beyond CASIC_LENGTH_MAX is noise: the next line is still found
    static const uint8_t not_casic[] = {0xBA, 0xCE, 0xFF, 0xFF};
    feed(&c, not_casic, sizeof(not_casic));
    CHECK(gnss_demux_idle(&c));
    feed_str(&c, "$GNGGA,000000.000,,,,,0,00,25.5,,,,,,*7A\r\n");
    CHECK_EQ_INT(lines, 4);
    // A lone 0xBA is dropped
    static const uint8_t lone[] = {0xBA, '$', 'G'};
    feed(&c, lone, sizeof(lone));
    feed_str(&c, "NGGA,000000.000,,,,,0,00,25.5,,,,,,*7A\r\n");
    CHECK_EQ_INT(lines, 5);
    CHECK_EQ_STR(last_line, "$GNGGA,000000.000,,,,,0,00,25.5,,,,,,*7A");
    CHECK_EQ_INT(c.casic_frames, 3);
  }

  return TEST_RESULT();
}
