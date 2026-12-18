#!/usr/bin/env python3
"""Receiver configuration files for zqclock_log.py --send-file.

A configuration file lists messages for the GNSS receiver, which
zqclock_log.py sends through the unit's host passthrough (the firmware
passes every byte from the host port to the receiver, except its own
$ZQCMD commands and $ttZQQ queries). One message per line; the first word
decides the kind, so other receivers' syntaxes can be added as new kinds:

  # comment                  also after a message, behind a space
  $PUBX,41,1,0007,0003,115200,0
                             NMEA sentence; *hh is added if missing and
                             checked if given
  UBX CFG-TMODE2 01 00 ...   u-blox UBX message: class and id by name or as
  UBX 06 3D 01 00 ...        two hex bytes, then the payload in hex (bytes
                             separated by spaces or written together, also
                             with class and id: UBX 0A04); sync bytes,
                             length and checksum are added
  B5 62 06 09 0D 00 ... 31 BF
                             complete UBX frame (e.g. copied from u-center);
                             length and checksum are checked
  wait 500                   pause in ms (e.g. after a receiver reset)

Any UBX class and id can be sent; the names are only a convenience for the
messages listed in UBX_NAMES. A UBX message of class CFG (0x06) is answered
by the receiver with ACK-ACK or ACK-NAK; the logger waits for it and stops
at a NAK or when none comes. CFG-RST (no answer) and all other messages are
sent without waiting.

Messages that work against the firmware are sent, but with a warning:
changing the receiver's baud rate (the firmware's baud search sets it back;
use the GB setting instead) and turning TIM-TP off (no qErr correction).
"""

import re
from functools import reduce

UBX_SYNC = b"\xb5\x62"
UBX_CLASS_ACK = 0x05
UBX_CLASS_CFG = 0x06

UBX_NAMES = {
    "ACK-NAK": (0x05, 0x00), "ACK-ACK": (0x05, 0x01),
    "CFG-PRT": (0x06, 0x00), "CFG-MSG": (0x06, 0x01), "CFG-RST": (0x06, 0x04),
    "CFG-CFG": (0x06, 0x09), "CFG-NAV5": (0x06, 0x24), "CFG-TP5": (0x06, 0x31),
    "CFG-GNSS": (0x06, 0x3E), "CFG-TMODE2": (0x06, 0x3D), "CFG-TMODE3": (0x06, 0x71),
    "CFG-VALSET": (0x06, 0x8A), "CFG-VALGET": (0x06, 0x8B), "CFG-VALDEL": (0x06, 0x8C),
    "MON-VER": (0x0A, 0x04), "NAV-PVT": (0x01, 0x07), "NAV-SAT": (0x01, 0x35),
    "TIM-TP": (0x0D, 0x01), "TIM-SVIN": (0x0D, 0x04),
}
UBX_IDS = {v: k for k, v in UBX_NAMES.items()}

# configuration keys (F9/F10) the firmware relies on, as in src/core/ubx.h
KEY_UART1_BAUDRATE = 0x40520001
KEY_MSGOUT_TIM_TP_UART1 = 0x2091017E


def nmea_checksum(body: str) -> str:
    """XOR of all characters between '$' and '*', as two hex digits."""
    return "%02X" % reduce(lambda acc, ch: acc ^ ord(ch), body, 0)


def ubx_checksum(data: bytes) -> bytes:
    """Fletcher checksum of class, id, length and payload."""
    a = b = 0
    for byte in data:
        a = (a + byte) & 0xFF
        b = (b + a) & 0xFF
    return bytes((a, b))


def ubx_frame(cls: int, msg_id: int, payload: bytes = b"") -> bytes:
    body = bytes((cls, msg_id)) + len(payload).to_bytes(2, "little") + payload
    return UBX_SYNC + body + ubx_checksum(body)


def ubx_name(cls: int, msg_id: int) -> str:
    return UBX_IDS.get((cls, msg_id), "UBX %02X %02X" % (cls, msg_id))


class Message:
    """One line of a configuration file, ready to send."""

    def __init__(self, line_no, kind, data=b"", name="", ack=None, wait_ms=0, warnings=()):
        self.line_no = line_no
        self.kind = kind          # "nmea", "ubx" or "wait"
        self.data = data          # bytes to send
        self.name = name          # for messages: e.g. "CFG-TMODE2" or "PUBX,41"
        self.ack = ack            # (class, id) whose ACK to wait for, or None
        self.wait_ms = wait_ms
        self.warnings = list(warnings)


def _hex_bytes(tokens, line_no):
    text = "".join(tokens)
    if not re.fullmatch(r"(?:[0-9A-Fa-f]{2})*", text):
        raise ValueError("line %d: payload must be hex bytes" % line_no)
    return bytes.fromhex(text)


def _ubx_warnings(cls, msg_id, payload):
    warnings = []
    if (cls, msg_id) == (0x06, 0x00) and payload:
        warnings.append("CFG-PRT changes port settings; if it changes the baud rate, the firmware's "
                        "baud search sets it back (set the rate with GB instead)")
    if (cls, msg_id) == (0x06, 0x01) and len(payload) >= 3 and payload[:2] == b"\x0d\x01" \
            and not any(payload[2:]):
        warnings.append("CFG-MSG turns TIM-TP off: no qErr correction (with GPS TX Auto the firmware "
                        "turns it on again after a receiver reset)")
    if (cls, msg_id) == (0x06, 0x8A) and len(payload) >= 4:
        pos, items = 4, payload[4:]
        # key/value pairs: 4-byte key, the size follows from bits 28..30
        while len(items) >= 4:
            key = int.from_bytes(items[:4], "little")
            size = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8}.get((key >> 28) & 7)
            if size is None or len(items) < 4 + size:
                warnings.append("CFG-VALSET: could not read the key/value list after byte %d" % pos)
                break
            value = int.from_bytes(items[4:4 + size], "little")
            if key == KEY_UART1_BAUDRATE:
                warnings.append("CFG-VALSET sets the UART1 baud rate to %d; the firmware's baud search "
                                "sets it back (set the rate with GB instead)" % value)
            if key == KEY_MSGOUT_TIM_TP_UART1 and value == 0:
                warnings.append("CFG-VALSET turns TIM-TP off on UART1: no qErr correction")
            items = items[4 + size:]
            pos += 4 + size
    return warnings


def _parse_ubx(tokens, line_no):
    if not tokens:
        raise ValueError("line %d: UBX needs a class and id" % line_no)
    if tokens[0].upper() in UBX_NAMES:
        cls, msg_id = UBX_NAMES[tokens[0].upper()]
        payload = _hex_bytes(tokens[1:], line_no)
    else:
        if not re.fullmatch(r"[0-9A-Fa-f]{2,}", tokens[0]):
            raise ValueError("line %d: UBX class and id: a name (%s) or two hex bytes"
                             % (line_no, ", ".join(sorted(UBX_NAMES))))
        data = _hex_bytes(tokens, line_no)
        if len(data) < 2:
            raise ValueError("line %d: UBX class and id: two hex bytes" % line_no)
        cls, msg_id, payload = data[0], data[1], data[2:]
    if len(payload) > 0xFFFF:
        raise ValueError("line %d: payload too long" % line_no)
    return cls, msg_id, payload


def _parse_frame(tokens, line_no):
    frame = _hex_bytes(tokens, line_no)
    if len(frame) < 8:
        raise ValueError("line %d: UBX frame too short" % line_no)
    length = int.from_bytes(frame[4:6], "little")
    if len(frame) != 8 + length:
        raise ValueError("line %d: UBX frame has %d bytes, its length field says %d"
                         % (line_no, len(frame), 8 + length))
    if ubx_checksum(frame[2:-2]) != frame[-2:]:
        raise ValueError("line %d: UBX checksum is %s, should be %s"
                         % (line_no, frame[-2:].hex(" ").upper(), ubx_checksum(frame[2:-2]).hex(" ").upper()))
    return frame[2], frame[3], frame[6:-2]


def _parse_nmea(text, line_no):
    if not all(32 <= ord(c) < 127 for c in text):
        raise ValueError("line %d: NMEA sentence with characters outside printable ASCII" % line_no)
    body, star, given = text[1:].partition("*")
    if star:
        if nmea_checksum(body) != given.upper():
            raise ValueError("line %d: checksum *%s, should be *%s" % (line_no, given, nmea_checksum(body)))
    if "*" in given or not body:
        raise ValueError("line %d: not a valid NMEA sentence" % line_no)
    if body.startswith("ZQCMD") or body[2:5] == "ZQQ":
        raise ValueError("line %d: $ZQCMD and $ttZQQ lines are taken by the firmware and never reach the "
                         "receiver (use --cmd or --load-settings)" % line_no)
    warnings = []
    fields = body.split(",")
    if fields[0] == "PUBX" and len(fields) > 1 and fields[1] == "41":
        warnings.append("PUBX,41 changes port settings; if it changes the baud rate, the firmware's baud "
                        "search sets it back (set the rate with GB instead)")
    name = ",".join(fields[:2]) if fields[0].startswith("P") else fields[0]
    return Message(line_no, "nmea", ("$%s*%s\r\n" % (body, nmea_checksum(body))).encode("ascii"),
                   name=name, warnings=warnings)


def parse_file(text: str):
    """Returns the list of Messages of a configuration file; raises ValueError
    naming the line for anything it cannot send exactly as written."""
    messages = []
    for line_no, raw in enumerate(text.splitlines(), 1):
        line = re.split(r"(?:^|\s)#", raw, maxsplit=1)[0].strip()
        if not line:
            continue
        if line.startswith("$"):
            messages.append(_parse_nmea(line, line_no))
            continue
        tokens = line.split()
        word = tokens[0].upper()
        if word == "WAIT":
            if len(tokens) != 2 or not tokens[1].isdigit() or not 0 < int(tokens[1]) <= 600000:
                raise ValueError("line %d: wait <ms>, 1 to 600000" % line_no)
            messages.append(Message(line_no, "wait", wait_ms=int(tokens[1]), name="wait %s ms" % tokens[1]))
            continue
        if word == "UBX":
            cls, msg_id, payload = _parse_ubx(tokens[1:], line_no)
        elif "".join(tokens).upper().startswith("B562"):
            cls, msg_id, payload = _parse_frame(tokens, line_no)
        else:
            raise ValueError("line %d: unknown kind %r (known: $ NMEA, UBX, B5 62 frame, wait)"
                             % (line_no, tokens[0]))
        ack = (cls, msg_id) if cls == UBX_CLASS_CFG and msg_id != 0x04 else None
        messages.append(Message(line_no, "ubx", ubx_frame(cls, msg_id, payload), name=ubx_name(cls, msg_id),
                                ack=ack, warnings=_ubx_warnings(cls, msg_id, payload)))
    if not any(m.kind != "wait" for m in messages):
        raise ValueError("no message to send")
    return messages


def describe(messages) -> str:
    """What --check-file prints: per line the message, its bytes and warnings."""
    out = []
    for m in messages:
        if m.kind == "wait":
            out.append("line %d: %s" % (m.line_no, m.name))
            continue
        what = "%s, %d bytes%s" % (m.name, len(m.data), ", waits for ACK" if m.ack else "")
        shown = m.data.decode("ascii").strip() if m.kind == "nmea" else m.data.hex(" ").upper()
        out.append("line %d: %s\n    %s" % (m.line_no, what, shown))
        out.extend("    warning: %s" % w for w in m.warnings)
    return "\n".join(out)


class UbxScanner:
    """Finds UBX frames with a valid checksum in a byte stream that also
    carries NMEA and the status sentences."""

    def __init__(self):
        self.buf = bytearray()

    def feed(self, data: bytes):
        self.buf += data
        frames = []
        while True:
            start = self.buf.find(UBX_SYNC)
            if start < 0:
                # keep a trailing 0xB5, it may start the next frame
                del self.buf[:-1 if self.buf.endswith(b"\xb5") else len(self.buf)]
                return frames
            del self.buf[:start]
            if len(self.buf) < 6:
                return frames
            length = int.from_bytes(self.buf[4:6], "little")
            if len(self.buf) < 8 + length:
                if length > 4096:
                    # implausible: not a frame start
                    del self.buf[:2]
                    continue
                return frames
            frame = bytes(self.buf[:8 + length])
            if ubx_checksum(frame[2:-2]) == frame[-2:]:
                frames.append((frame[2], frame[3], frame[6:-2]))
                del self.buf[:8 + length]
            else:
                del self.buf[:2]


def send_messages(port, messages, log=print, ack_timeout_s=2.0, gap_s=0.1, sleep=None, clock=None) -> int:
    """Sends the messages in order; for CFG messages waits for the ACK.
    Returns 0 if all were sent (and acknowledged), 1 at the first failure."""
    import time
    sleep = sleep or time.sleep
    clock = clock or time.monotonic
    scanner = UbxScanner()
    for m in messages:
        if m.kind == "wait":
            log("line %d: %s" % (m.line_no, m.name))
            sleep(m.wait_ms / 1000.0)
            continue
        for w in m.warnings:
            log("line %d: warning: %s" % (m.line_no, w))
        if m.ack:
            port.reset_input_buffer()
        port.write(m.data)
        port.flush()
        if not m.ack:
            log("line %d: %s sent" % (m.line_no, m.name))
            sleep(gap_s)
            continue
        deadline = clock() + ack_timeout_s
        answer = None
        while answer is None and clock() < deadline:
            for cls, msg_id, payload in scanner.feed(port.read(max(1, getattr(port, "in_waiting", 0)))):
                if cls == UBX_CLASS_ACK and payload[:2] == bytes(m.ack):
                    answer = "ACK" if msg_id == 0x01 else "NAK"
        if answer == "ACK":
            log("line %d: %s acknowledged" % (m.line_no, m.name))
            continue
        if answer == "NAK":
            log("line %d: %s refused by the receiver (ACK-NAK); stopped" % (m.line_no, m.name))
        else:
            log("line %d: no answer to %s within %.0f s; stopped (receiver without UBX output on this port, "
                "or the answer was dropped on a full host port: HD in sentence 96)"
                % (m.line_no, m.name, ack_timeout_s))
        return 1
    return 0


EXAMPLE = """\
# comment
$PUBX,40,GLL,0,0,0,0,0,0          # NMEA without checksum
$PUBX,40,GSA,0,0,0,0,0,0*4E
UBX CFG-MSG 0D 01 01              # TIM-TP on, by name
UBX 06 01 0D 01 00                # TIM-TP off: warning
wait 500
B5 62 06 09 0D 00 00 00 00 00 FF FF 00 00 00 00 00 00 17 31 BF
UBX 0A04                          # MON-VER poll, no ACK
"""


class FakeReceiver:
    """Answers CFG messages with ACK-ACK (NAK for CFG-TP5), with NMEA and
    status sentences in between, as the host passthrough delivers them."""

    def __init__(self):
        self.sent, self.out = [], bytearray()

    def write(self, data):
        self.sent.append(bytes(data))
        if data[:2] == UBX_SYNC and data[2] == UBX_CLASS_CFG:
            ack = 0x00 if data[3] == 0x31 else 0x01
            self.out += b"$GPGGA,unrelated*00\r\n" + ubx_frame(0x05, ack, data[2:4])[:5]
            self.out += ubx_frame(0x05, ack, data[2:4])[5:] + b"$ZQTXT,01,01,93,O=0*00\r\n"

    def flush(self):
        pass

    def reset_input_buffer(self):
        pass

    @property
    def in_waiting(self):
        return len(self.out)

    def read(self, n):
        data, self.out = bytes(self.out[:n]), self.out[n:]
        return data


def selftest() -> int:
    checks = {}
    msgs = parse_file(EXAMPLE)
    checks["kinds"] = [m.kind for m in msgs] == ["nmea", "nmea", "ubx", "ubx", "wait", "ubx", "ubx"]
    checks["nmea checksum added"] = msgs[0].data == b"$PUBX,40,GLL,0,0,0,0,0,0*%s\r\n" % \
        nmea_checksum("PUBX,40,GLL,0,0,0,0,0,0").encode()
    # CFG-MSG TIM-TP rate 1, as the firmware builds it (test/test_ubx.c)
    checks["ubx frame"] = msgs[2].data == bytes.fromhex("B5 62 06 01 03 00 0D 01 01 19 69")
    checks["frame kept"] = msgs[5].data == bytes.fromhex(EXAMPLE.splitlines()[6])
    checks["acks"] = [m.ack for m in msgs if m.kind == "ubx"] == [(6, 1), (6, 1), (6, 9), None]
    checks["warnings"] = [bool(m.warnings) for m in msgs] == [False, False, False, True, False, False, False]
    valset = bytes((0, 1, 0, 0)) + KEY_UART1_BAUDRATE.to_bytes(4, "little") + (115200).to_bytes(4, "little") \
        + KEY_MSGOUT_TIM_TP_UART1.to_bytes(4, "little") + b"\x00"
    checks["valset warnings"] = len(_ubx_warnings(0x06, 0x8A, valset)) == 2
    bad = {
        "$PUBX,40,GSA,0,0,0,0,0,0*00": "checksum",
        "$ZQCMD,LOOP,MANUAL": "firmware",
        "$CCZQQ,TXT": "firmware",
        "UBX CFG-XYZ 01": "class and id",
        "UBX 06 01 0D 1": "hex",
        "B5 62 06 09 0D 00 00 00": "length",
        "B5 62 06 01 03 00 0D 01 01 1A 5F": "checksum",
        "FOO 1": "unknown kind",
        "wait": "wait",
        "# only a comment": "no message",
    }
    for text, why in bad.items():
        try:
            parse_file(text)
            checks["refused: " + text] = False
        except ValueError as e:
            checks["refused: " + text] = why in str(e)
    port, lines = FakeReceiver(), []
    rc = send_messages(port, msgs, log=lines.append, sleep=lambda s: None)
    checks["sent and acknowledged"] = rc == 0 and len(port.sent) == 6 and sum("acknowledged" in l for l in lines) == 3
    port, lines = FakeReceiver(), []
    rc = send_messages(port, parse_file("UBX CFG-TP5 00\nUBX CFG-CFG 00"), log=lines.append, sleep=lambda s: None)
    checks["NAK stops"] = rc == 1 and len(port.sent) == 1 and "ACK-NAK" in lines[-1]

    class Silent(FakeReceiver):
        def write(self, data):
            self.sent.append(bytes(data))

    t = [0.0]

    def clock():
        t[0] += 0.5
        return t[0]

    port, lines = Silent(), []
    rc = send_messages(port, parse_file("UBX CFG-CFG 00"), log=lines.append, sleep=lambda s: None, clock=clock)
    checks["timeout stops"] = rc == 1 and "no answer" in lines[-1]
    scanner = UbxScanner()
    frame = ubx_frame(0x0D, 0x01, bytes(16))
    got = [scanner.feed(b"\xb5$GP\xb5") + scanner.feed(frame[:3]), scanner.feed(frame[3:] + b"\xb5\x62\xff\xff")]
    checks["scanner"] = got[0] == [] and got[1] == [(0x0D, 0x01, bytes(16))]
    failed = [k for k, v in checks.items() if not v]
    print("selftest receiver", "OK" if not failed else "FAILED: %s" % failed)
    return 1 if failed else 0


if __name__ == "__main__":
    import sys
    sys.exit(selftest())
