#include "ubx.h"

#include <string.h>

enum { S_CLASS, S_ID, S_LEN1, S_LEN2, S_PAYLOAD, S_CK_A, S_CK_B };

void ubx_parser_start(ubx_parser_t* p)
{
    p->state = S_CLASS;
    p->ck_a  = 0;
    p->ck_b  = 0;
    p->pos   = 0;
}

static void checksum(ubx_parser_t* p, uint8_t c)
{
    p->ck_a = (uint8_t)(p->ck_a + c);
    p->ck_b = (uint8_t)(p->ck_b + p->ck_a);
}

ubx_result_t ubx_parser_byte(ubx_parser_t* p, uint8_t c)
{
    switch (p->state) {
        case S_CLASS:
            p->cls = c;
            checksum(p, c);
            p->state = S_ID;
            return UBX_BUSY;
        case S_ID:
            p->id = c;
            checksum(p, c);
            p->state = S_LEN1;
            return UBX_BUSY;
        case S_LEN1:
            p->len = c;
            checksum(p, c);
            p->state = S_LEN2;
            return UBX_BUSY;
        case S_LEN2:
            p->len = (uint16_t)(p->len | (c << 8));
            checksum(p, c);
            p->state = p->len ? S_PAYLOAD : S_CK_A;
            return UBX_BUSY;
        case S_PAYLOAD:
            if (p->pos < UBX_PAYLOAD_MAX) {
                p->payload[p->pos] = c; // longer payloads are counted, not stored
            }
            checksum(p, c);
            if (++p->pos == p->len) {
                p->state = S_CK_A;
            }
            return UBX_BUSY;
        case S_CK_A:
            p->ck_a_ok = (c == p->ck_a);
            p->state   = S_CK_B;
            return UBX_BUSY;
        default: // S_CK_B
            return (p->ck_a_ok && c == p->ck_b && p->len <= UBX_PAYLOAD_MAX) ? UBX_FRAME : UBX_BAD;
    }
}

size_t ubx_build(uint8_t* out, size_t size, uint8_t cls, uint8_t id, const uint8_t* payload, uint16_t len)
{
    if (size < (size_t)len + 8u) {
        return 0;
    }
    out[0] = UBX_SYNC1;
    out[1] = UBX_SYNC2;
    out[2] = cls;
    out[3] = id;
    out[4] = (uint8_t)len;
    out[5] = (uint8_t)(len >> 8);
    if (len) {
        memcpy(out + 6, payload, len);
    }
    uint8_t a = 0, b = 0;
    for (size_t i = 2; i < 6u + len; i++) {
        a = (uint8_t)(a + out[i]);
        b = (uint8_t)(b + a);
    }
    out[6 + len] = a;
    out[7 + len] = b;
    return (size_t)len + 8u;
}

static uint32_t u4(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

bool ubx_decode_tim_tp(const ubx_parser_t* p, ubx_tim_tp_t* out)
{
    if (p->cls != UBX_CLASS_TIM || p->id != UBX_ID_TIM_TP || p->len != 16) {
        return false;
    }
    out->tow_ms     = u4(p->payload);
    out->qerr_ps    = (int32_t)u4(p->payload + 8);
    out->week       = (uint16_t)(p->payload[12] | (p->payload[13] << 8));
    out->qerr_valid = !(p->payload[14] & 0x10u);
    return true;
}

bool ubx_mon_ver_is_timing(const ubx_parser_t* p)
{
    // swVersion[30], hwVersion[10], then extension[30] * N
    if (p->cls != UBX_CLASS_MON || p->id != UBX_ID_MON_VER || p->len < 40 || p->len > UBX_PAYLOAD_MAX) {
        return false;
    }
    for (uint16_t off = 40; off + 30u <= p->len; off = (uint16_t)(off + 30u)) {
        char ext[31];
        memcpy(ext, p->payload + off, 30);
        ext[30] = '\0';
        if (strncmp(ext, "FWVER=TIM", 9) == 0) {
            return true;
        }
    }
    return false;
}

size_t ubx_build_enable_tim_tp_m8(uint8_t* out, size_t size)
{
    // CFG-MSG, short form: msgClass, msgID, rate on the current port
    const uint8_t payload[3] = { UBX_CLASS_TIM, UBX_ID_TIM_TP, 1 };
    return ubx_build(out, size, UBX_CLASS_CFG, UBX_ID_CFG_MSG, payload, sizeof(payload));
}

size_t ubx_build_enable_tim_tp_valset(uint8_t* out, size_t size)
{
    // CFG-VALSET: version 0, layers = RAM, 2 reserved, key (U4), value (U1)
    const uint32_t key        = UBX_KEY_MSGOUT_TIM_TP_UART1;
    const uint8_t  payload[9] = { 0x00, 0x01, 0x00, 0x00, (uint8_t)key, (uint8_t)(key >> 8), (uint8_t)(key >> 16),
                                  (uint8_t)(key >> 24), 1 };
    return ubx_build(out, size, UBX_CLASS_CFG, UBX_ID_CFG_VALSET, payload, sizeof(payload));
}

size_t ubx_build_poll_mon_ver(uint8_t* out, size_t size)
{
    return ubx_build(out, size, UBX_CLASS_MON, UBX_ID_MON_VER, NULL, 0);
}

static void put_u32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

size_t ubx_build_set_baud_prt(uint8_t* out, size_t size, uint32_t baud)
{
    // portID 1, reserved, txReady 0, mode 0x08D0 (8 bits, no parity, 1 stop),
    // baudRate, inProtoMask 0x0007, outProtoMask 0x0003, flags 0, reserved
    uint8_t payload[20] = { 1, 0, 0, 0 };
    put_u32(&payload[4], 0x000008D0u);
    put_u32(&payload[8], baud);
    payload[12] = 0x07;
    payload[14] = 0x03;
    return ubx_build(out, size, UBX_CLASS_CFG, UBX_ID_CFG_PRT, payload, sizeof(payload));
}

size_t ubx_build_set_baud_valset(uint8_t* out, size_t size, uint32_t baud)
{
    // CFG-VALSET: version 0, layers = RAM, 2 reserved, key (U4), value (U4)
    uint8_t payload[12] = { 0x00, 0x01, 0x00, 0x00 };
    put_u32(&payload[4], UBX_KEY_UART1_BAUDRATE);
    put_u32(&payload[8], baud);
    return ubx_build(out, size, UBX_CLASS_CFG, UBX_ID_CFG_VALSET, payload, sizeof(payload));
}
