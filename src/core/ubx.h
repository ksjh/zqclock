/*
 * u-blox UBX binary protocol: frame parser, message builder and the few
 * messages the firmware uses.
 *
 * Frame: 0xB5 0x62, class, id, length (U2, little endian), payload,
 * CK_A, CK_B (8-bit Fletcher over class .. payload).
 *
 * UBX-TIM-TP (0x0D 0x01, 16 bytes) describes the *next* pulse at
 * TIMEPULSE0: towMS U4 [ms], towSubMS U4 [2^-32 ms], qErr I4 [ps],
 * week U2, flags X1 (bit 4 qErrInvalid), refInfo X1
 * (u-blox F10 TIM 3.01 interface description, UBX-23003447, 3.18.3).
 */
#ifndef UBX_H
#define UBX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UBX_SYNC1 0xB5
#define UBX_SYNC2 0x62
// Longer frames are skipped (still kept in sync). Room for a MON-VER with
// ten extensions (40 + 10 * 30): from M8 on the reply is longer than 160.
#define UBX_PAYLOAD_MAX 340

#define UBX_CLASS_ACK 0x05
#define UBX_CLASS_CFG 0x06
#define UBX_CLASS_MON 0x0A
#define UBX_CLASS_TIM 0x0D
#define UBX_ID_TIM_TP 0x01
#define UBX_ID_MON_VER 0x04
#define UBX_ID_CFG_PRT 0x00
#define UBX_ID_CFG_MSG 0x01
#define UBX_ID_CFG_VALSET 0x8A

// CFG-MSGOUT-UBX_TIM_TP_UART1 (F9/F10 configuration interface)
#define UBX_KEY_MSGOUT_TIM_TP_UART1 0x2091017Eu
#define UBX_KEY_UART1_BAUDRATE 0x40520001u

typedef enum { UBX_BUSY, UBX_FRAME, UBX_BAD } ubx_result_t;

typedef struct {
  uint8_t state;
  uint8_t cls, id;
  uint16_t len, pos;
  uint8_t ck_a, ck_b;
  bool ck_a_ok;
  uint8_t payload[UBX_PAYLOAD_MAX];
} ubx_parser_t;

// Starts a frame after the two sync bytes have been seen
void ubx_parser_start(ubx_parser_t *p);
// Feeds the bytes after the sync bytes; UBX_FRAME: a valid frame is in p
ubx_result_t ubx_parser_byte(ubx_parser_t *p, uint8_t c);

// Builds a frame; returns its length (8 + len) or 0 if out is too small
size_t ubx_build(uint8_t *out, size_t size, uint8_t cls, uint8_t id,
                 const uint8_t *payload, uint16_t len);

typedef struct {
  uint32_t tow_ms;
  int32_t qerr_ps;
  uint16_t week;
  bool qerr_valid;
} ubx_tim_tp_t;

bool ubx_decode_tim_tp(const ubx_parser_t *p, ubx_tim_tp_t *out);

// True for a frame only a u-blox receiver sends. ACK-ACK and ACK-NAK do not
// count: the ATGM336H answers UBX commands with them, too.
bool ubx_shows_ublox(const ubx_parser_t *p);

// True if a MON-VER reply names timing firmware ("FWVER=TIM ..." extension)
bool ubx_mon_ver_is_timing(const ubx_parser_t *p);

// Configuration frames that enable TIM-TP once per second on the port the
// receiver gets them on (M8: CFG-MSG) or on UART1 (F9/F10: CFG-VALSET, RAM
// layer)
size_t ubx_build_enable_tim_tp_m8(uint8_t *out, size_t size);
size_t ubx_build_enable_tim_tp_valset(uint8_t *out, size_t size);
size_t ubx_build_poll_mon_ver(uint8_t *out, size_t size);

// Baud rate of UART1, RAM layer only: u-blox 6/7/8 (CFG-PRT: 8N1, input
// UBX+NMEA+RTCM, output UBX+NMEA) and F9/F10 (CFG-VALSET)
size_t ubx_build_set_baud_prt(uint8_t *out, size_t size, uint32_t baud);
size_t ubx_build_set_baud_valset(uint8_t *out, size_t size, uint32_t baud);

#endif
