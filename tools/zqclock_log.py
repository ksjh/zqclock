#!/usr/bin/env python3
"""Log the status of a GPSDO running zqclock (ksjh/zqclock) to CSV.

The firmware sends standard NMEA 0183 TXT sentences with talker ZQ on its
host port, between the passed-through receiver sentences:

  89  TC=chip temperature deg C;VD=supply voltage VDD mV: from the internal
      sensors of the MCU, empty if not available (every 10 s)
  90  ID=ksjh/zqclock;PROTO=1;FW=...;UID=...;CK=system clock MHz;HS=HSE mode B bypass/X crystal
      (start-up, every 60 s, on query)
  91  S=state;X=time error ns;F=frequency ppb;P=pwm;T=tau s;C=second counter (every second)
  92  N=sats used;Q=fix quality;L=s locked;H=s holdover;RF=reference G/P;V=sats in view;
      EL=EFC limit since the last lock -1/0/1                     (every second)
  93  O=outliers;R=resyncs;E=NMEA errors;M=missing PPS s;RC=cause of the last reset
      P power-on/W watchdog/S software/X reset pin/L low-power/U unknown;
      CF=10 MHz failures since power-up, up to 9                  (every 10 s)
  94  QS=qErr sign;QE=last qErr ps;QC=corrected;QA=pairing alarms
      (every 10 s, only with a u-blox receiver sending TIM-TP)
  95  SG/SR/SE/SC/SJ/SI=used/in view per constellation (every 10 s, only
      reported constellations)
  96  B=GPS baud in use;BS=0 configured/1 searching/2 other rate kept;
      HD=messages dropped towards the host;GO/HO=GPS/host RX overflows (every 10 s)
  97  KS=calibration V valid/N none/C,W,F stage while calibrating;K=EFC slope ppt per
      PWM step;Z=PWM for nominal frequency;KT=EFC settling time s;KE=error of the
      last failed calibration while there is no valid one;KN=failed calibrations
      since start-up;KF=calibration format (every 10 s and on the query $CCZQQ,CAL; K, Z and
      KT empty unless KS=V)
  98  CMD=command;OK=1 / ERR=reason / CONF=token: reply to a $ZQCMD command
  99  settings in two parts (02,01 and 02,02): UO=UTC offset h;DF=date format;
      CT=contrast %;PO=PPS offset ns (0.1 ns);PF=PPS output 10/100/200/500 or IRIGH |
      TM=Tau max s;GB=GPS baud;SO=status output 1/0;QM=qErr AUTO/OFF;
      RM=reference GNSS/PPS;GT=GPS TX AUTO/LISTEN (start-up, every 60 s,
      after a change, on the query $CCZQQ,CFG)

With a u-blox receiver the passthrough also carries binary UBX frames; a
status sentence directly behind one is found within the "line".

Status sentences are only used after the identification has been seen on the
port, so other devices using ZQ TXT sentences are not misinterpreted. With
--query the script asks for the identification ($CCZQQ,TXT) and the settings
($CCZQQ,CFG) instead of waiting for the periodic ones.

One CSV row per second; the values of the 10 s sentences are repeated until
they change, FW and CK come from sentence 90.

--evaluate reads such CSV files (several files of one unit may be given in
order) and prints a report per run (a run ends where C restarts, i.e. at a
power-up or reset): the state sequence with the calibration stages, the
calibration result, the warm-up of the OCXO after power-up (from F, the
loop's estimate of the OCXO offset at the calibrated PWM), the time error
while locked and the frequency trend over long locked stretches, and from
manual EFC (state M): the EFC curve (K, curvature, PWM for zero offset)
from the settled F at each PWM value, and the drift and Allan deviation of
the free-running OCXO from X over long stretches at one PWM value. See
doc/characterisation.md for the procedure.

--cmd sends one command ($ZQCMD, see doc/firmware.md) and prints the reply;
--list-commands lists the commands and the keys and values of SET (e.g.
SET,TM,600). A SET the firmware would refuse is refused before sending.
RECAL and RESET are answered with a token; with --yes the script confirms
with it at once. The exit status is 0 if the command was carried out.

--baud is the rate of the unit's host port, which runs at the receiver's
rate (default 9600). --baud auto finds it: the script sends the
identification query at each rate the firmware's receiver search uses
(9600, 115200, 460800, 38400, 57600, 19200, 230400) until the unit
answers, then goes on at that rate. A query at a wrong rate arrives as
a few bytes of garbage, which the firmware may pass on to the receiver
(with GPS TX on AUTO); receivers discard such bytes.

--sweep logs as usual and meanwhile runs an EFC sweep: once the unit has
been locked for --wait-locked seconds (default 7200, 0: at once) it opens
the loop (LOOP,MANUAL), sets each PWM value for --dwell seconds (default
300, counted with the unit's second counter C), closes the loop again
(LOOP,AUTO) and exits (status 0, or 1 if a command failed; the loop is
then closed as well). Values: "2000:62000:10000" (start:stop:step),
"2000,12000,22000", or "hold" for a free-running stretch at the PWM the
loop left. Interrupting the script during the sweep closes the loop.

--save-settings FILE writes the unit's settings (sentence 99) to a text
file, one KEY=VALUE line each, with the unit, firmware and time as
comments; lines starting with # are notes and may be added. The
calibration is not included. --load-settings FILE sets them again: only
values that differ, GB last (the host port follows it, the script then
uses the new rate), and checks the result; settings missing from the file
stay as they are. Exit status 0 if the unit then matches the file.

--save-calibration FILE writes the calibration (KF, K, Z, KT of sentence
97) to a file of its own; the unit must have a valid one. It belongs to
the board (OCXO and EFC circuit), not to the MCU. --load-calibration FILE
stores it with the CAL command, confirms with the token by itself, and
checks sentence 97 afterwards; a file of another calibration format (KF)
is refused. The loop then starts over with the loaded calibration.

--send-file FILE sends messages to the GNSS receiver through the unit's
host passthrough: NMEA sentences and u-blox UBX messages, one per line
(format in tools/zqclock_receiver.py, example in
tools/receiver/m8t-survey-in.txt). Checksums are added where missing and
checked where given; the whole file is checked before anything is sent.
For each UBX CFG message the script waits for the receiver's ACK and stops
at a NAK or when none comes. --check-file FILE only checks the file and
prints the bytes that would be sent, with warnings for messages that work
against the firmware (the receiver's baud rate, TIM-TP off).

--characterise runs the measurements of doc/characterisation.md in one go
while logging to -o <name>.csv: the EFC sweep (after --wait-locked seconds
locked), a free-running stretch at the PWM the loop left (--hold seconds,
again after --wait-locked locked) and a locked run (--run seconds). It
writes <name>-settings.txt and <name>-calibration.txt (and -end versions
if they changed), <name>-events.txt (what happened when, UTC) and at the
end <name>-report.txt (the evaluation). --sweep none skips the sweep,
--hold 0 / --run 0 the other stages.

Usage: zqclock_log.py /dev/ttyUSB0 [--baud 9600|auto] [--query] [-o status.csv]
       zqclock_log.py --list-commands
       zqclock_log.py /dev/ttyUSB0 --cmd LOOP,MANUAL
       zqclock_log.py /dev/ttyUSB0 --cmd RECAL --yes
       zqclock_log.py /dev/ttyUSB0 --cmd SET,PF,IRIGH
       zqclock_log.py /dev/ttyUSB0 --baud auto --cmd SET,CT,80   (contrast, display unreadable)
       zqclock_log.py /dev/ttyUSB0 --save-settings unit.txt
       zqclock_log.py /dev/ttyUSB0 --load-settings unit.txt
       zqclock_log.py /dev/ttyUSB0 --save-calibration board-a.cal
       zqclock_log.py /dev/ttyUSB0 --load-calibration board-a.cal
       zqclock_log.py --check-file m8t-survey-in.txt
       zqclock_log.py /dev/ttyUSB0 --send-file m8t-survey-in.txt
       zqclock_log.py /dev/ttyUSB0 -o status.csv --sweep 2000:62000:10000
       zqclock_log.py /dev/ttyUSB0 -o status.csv --sweep hold --dwell 86400
       zqclock_log.py /dev/ttyUSB0 -o unit.csv --characterise
       zqclock_log.py --evaluate status.csv [more.csv ...]
       zqclock_log.py --selftest
Requires pyserial for logging (not for --selftest).
"""

import argparse
import csv
import datetime
import os
import re
import sys
from functools import reduce

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from zqclock_flash_settings import SETTING_HELP, SETTING_KEYS, check_setting  # noqa: E402
import zqclock_receiver  # noqa: E402

SIGNATURE = "ksjh/zqclock"
SUPPORTED_PROTO = 1
COLUMNS = ["host_time_utc", "uid", "FW", "CK", "HS", "S", "X", "F", "P", "T", "C", "N", "Q", "L", "H", "RF", "V", "EL", "O", "R", "E", "M", "RC", "CF", "QS", "QE", "QC", "QA", "SG", "SR", "SE", "SC", "SJ", "SI", "B", "BS", "HD", "GO", "HO", "KS", "K", "Z", "KT", "KE", "KN", "KF", "UO", "DF", "CT", "PO", "PF", "TM", "GB", "SO", "QM", "RM", "GT", "TC", "VD"]


def checksum(body: str) -> str:
    """XOR of all characters between '$' and '*', as two hex digits."""
    return "%02X" % reduce(lambda acc, ch: acc ^ ord(ch), body, 0)


def parse_zqtxt(line: str):
    """Returns (text_id, {key: value}) for a valid $ZQTXT sentence, else None."""
    line = line.strip()
    if not line.startswith("$") or "*" not in line:
        return None
    body, _, given = line[1:].rpartition("*")
    if checksum(body) != given.upper():
        return None
    fields = body.split(",")
    if len(fields) != 5 or fields[0] != "ZQTXT":
        return None
    try:
        text_id = int(fields[3])
    except ValueError:
        return None
    values = {}
    for item in fields[4].split(";"):
        key, sep, value = item.partition("=")
        if sep:
            values[key] = value
    return text_id, values


def id_query() -> bytes:
    body = "CCZQQ,TXT"
    return ("$%s*%s\r\n" % (body, checksum(body))).encode("ascii")


def settings_query() -> bytes:
    body = "CCZQQ,CFG"
    return ("$%s*%s\r\n" % (body, checksum(body))).encode("ascii")


def command(text: str) -> bytes:
    """$ZQCMD sentence for e.g. "LOOP,MANUAL", with checksum and CR LF."""
    body = "ZQCMD," + text
    return ("$%s*%s\r\n" % (body, checksum(body))).encode("ascii")


# More than any line at the right rate (NMEA: 82)
LINE_MAX = 256


class LineLimit:
    """Mix-in for a serial port: readline() returns after LINE_MAX bytes at the
    latest. The port's timeout only ends it after a pause in the data. A port
    faster than the unit receives no line end at all, so without the limit
    readline() would block for as long as the unit sends."""

    def readline(self, size=LINE_MAX):
        return super().readline(size)


def read_sentences(port, wanted, timeout_s):
    """Reads lines until every text id in `wanted` (a dict id -> number of
    parts) has been seen; returns {id: merged values} or None on timeout."""
    import time
    seen, values = {}, {}
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        raw = port.readline()
        start = raw.find(b"$ZQTXT,")
        if start < 0:
            continue
        line = raw[start:].decode("ascii", errors="replace").strip()
        parsed = parse_zqtxt(line)
        if not parsed or parsed[0] not in wanted:
            continue
        tid, vals = parsed
        part = line.split(",")[2]
        seen.setdefault(tid, set()).add(part)
        values.setdefault(tid, {}).update(vals)
        if all(len(seen.get(t, ())) >= n for t, n in wanted.items()):
            return values
    return None


# Rates of the firmware's receiver search, in its order (src/core/baud_search.c)
BAUD_ORDER = (9600, 115200, 460800, 38400, 57600, 19200, 230400)


def find_baud(port, timeout_s: float = 1.0):
    """Sets the port to the rate at which the unit answers the identification
    query and returns it, or None if it answers at none of BAUD_ORDER."""
    for rate in BAUD_ORDER:
        port.baudrate = rate
        port.reset_input_buffer()
        port.write(id_query())
        got = read_sentences(port, {90: 1}, timeout_s)
        if got is not None and got[90].get("ID") == SIGNATURE:
            return rate
    return None


def exchange(port, text: str, timeout_s: float = 3.0):
    """Sends one command and returns its reply (dict from sentence 98), or None."""
    import time
    word = text.split(",")[0].upper()
    port.write(command(text))
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        raw = port.readline()
        start = raw.find(b"$ZQTXT,")
        parsed = parse_zqtxt(raw[start:].decode("ascii", errors="replace")) if start >= 0 else None
        if parsed and parsed[0] == 98 and parsed[1].get("CMD") == word[:8]:
            return parsed[1]
    return None


def command_list() -> str:
    """The commands of --cmd, with the keys and values of SET."""
    lines = ["Commands for --cmd ($ZQCMD, see doc/firmware.md), answered with sentence 98:",
             "  LOOP,MANUAL | LOOP,AUTO  open or close the loop (not saved)",
             "  EFC,<0..65535>           EFC PWM, only with the loop open (not saved)",
             "  RECAL                    new calibration (confirm: --yes)",
             "  RESET                    factory reset, calibration included (confirm: --yes)",
             "  CAL,...                  store a calibration: use --load-calibration",
             "  SET,<key>,<value>        one setting, saved; values as sentence 99 reports them:"]
    for key in SETTING_KEYS:
        what, values = SETTING_HELP[key]
        lines.append("    %-3s %-29s %s" % (key, what, values))
    return "\n".join(lines)


def check_command(text: str):
    """Raises ValueError for a SET the firmware would refuse."""
    f = text.split(",")
    if f[0].upper() == "SET":
        if len(f) != 3:
            raise ValueError("SET needs a key and a value: SET,<key>,<value>")
        check_setting(f[1], f[2])


def run_command(port, text: str, yes: bool, timeout_s: float = 3.0) -> int:
    """Sends a command, waits for its reply (98); confirms RECAL/RESET if asked."""
    word = text.split(",")[0].upper()
    reply = exchange(port, text, timeout_s)
    if reply is not None:
        print("reply: " + ";".join("%s=%s" % kv for kv in reply.items()))
        if "CONF" in reply:
            if not yes:
                print("confirm within 10 s with --cmd %s,%s (or use --yes)" % (word, reply["CONF"]))
                return 1
            return run_command(port, "%s,%s" % (word, reply["CONF"]), False, timeout_s)
        return 0 if reply.get("OK") == "1" else 1
    print("no reply", file=sys.stderr)
    return 1


# ---------------------------------------------------------------- settings file

def read_unit(port, timeout_s=5.0):
    """Identification (90) and settings (99, both parts) of the unit, by query."""
    port.write(id_query())
    port.write(settings_query())
    got = read_sentences(port, {90: 1, 99: 2}, timeout_s)
    if got is None or got[90].get("ID") != SIGNATURE:
        return None, None
    return got[90], got[99]


def format_settings(ident, settings, saved_utc):
    """The settings file: comments, then KEY=VALUE in the order of sentence 99."""
    lines = ["# zqclock settings (tools/zqclock_log.py --save-settings)",
             "# unit %s, firmware %s, saved %s" % (ident.get("UID", "?"), ident.get("FW", "?"), saved_utc),
             "# restore with: tools/zqclock_log.py <port> --load-settings <this file>",
             "# keys and values as in status sentence 99 (doc/firmware.md); the",
             "# calibration is not included, it belongs to the unit"]
    lines += ["%s=%s" % kv for kv in settings.items()]
    return "\n".join(lines) + "\n"


def parse_settings(text):
    """{key: value} from a settings or calibration file; raises ValueError on a malformed line."""
    settings = {}
    for n, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        key, sep, value = line.partition("=")
        key, value = key.strip(), value.strip()
        if not sep or not re.fullmatch(r"[A-Z]{1,2}", key) or not re.fullmatch(r"[A-Za-z0-9/.+-]{1,12}", value):
            raise ValueError("line %d: %r is not KEY=VALUE" % (n, line))
        if key in settings:
            raise ValueError("line %d: %s given twice" % (n, key))
        settings[key] = value
    return settings


def calibration_query() -> bytes:
    body = "CCZQQ,CAL"
    return ("$%s*%s\r\n" % (body, checksum(body))).encode("ascii")


def read_calibration(port, timeout_s=5.0):
    """Identification (90) and calibration (97) of the unit, by query."""
    port.write(id_query())
    port.write(calibration_query())
    got = read_sentences(port, {90: 1, 97: 1}, timeout_s)
    if got is None or got[90].get("ID") != SIGNATURE:
        return None, None
    return got[90], got[97]


CAL_KEYS = ["KF", "K", "Z", "KT"]


def save_calibration(port, path) -> int:
    ident, cal = read_calibration(port)
    if cal is None:
        print("no answer from a zqclock unit", file=sys.stderr)
        return 1
    if cal.get("KS") != "V":
        print("the unit has no valid calibration (KS=%s)" % cal.get("KS"), file=sys.stderr)
        return 1
    with open(path, "w") as f:
        f.write(format_calibration(ident, cal, utc_now()))
    print("saved the calibration of unit %s to %s" % (ident.get("UID"), path))
    return 0


def load_calibration(port, path, log=print, timeout_s=5.0) -> int:
    """Stores the calibration of the file in the unit (CAL, confirmed) and checks it."""
    with open(path) as f:
        text = f.read()
    wanted = parse_settings(text)
    missing = [k for k in CAL_KEYS if k not in wanted]
    if missing or set(wanted) - set(CAL_KEYS):
        log("not a calibration file: needs exactly %s" % ", ".join(CAL_KEYS))
        return 1
    ident, cal = read_calibration(port, timeout_s)
    if cal is None:
        log("no answer from a zqclock unit")
        return 1
    m = re.search(r"^# unit (\S+),", text, re.M)
    if m and m.group(1) != ident.get("UID"):
        log("note: the file was saved by MCU %s, this is MCU %s (as expected after changing it)"
            % (m.group(1), ident.get("UID")))
    if cal.get("KF") != wanted["KF"]:
        log("the unit uses calibration format %s, the file has %s: not loaded" % (cal.get("KF"), wanted["KF"]))
        return 1
    if cal.get("KS") == "V" and all(cal.get(k) == wanted[k] for k in CAL_KEYS):
        log("the unit already has this calibration")
        return 0
    args = ",".join(wanted[k] for k in CAL_KEYS)
    reply = exchange(port, "CAL," + args)
    if reply is None or "CONF" not in reply:
        log("CAL refused: %s" % ("no reply" if reply is None else ";".join("%s=%s" % kv for kv in reply.items())))
        return 1
    reply = exchange(port, "CAL,%s,%s" % (args, reply["CONF"]))
    if reply is None or reply.get("OK") != "1":
        log("CAL failed: %s" % ("no reply" if reply is None else ";".join("%s=%s" % kv for kv in reply.items())))
        return 1
    _, now = read_calibration(port, timeout_s)
    if now is None or now.get("KS") != "V" or any(now.get(k) != wanted[k] for k in CAL_KEYS):
        log("the unit does not report the loaded calibration: %s" % now)
        return 1
    log("calibration loaded (K=%s, Z=%s, KT=%s, was %s); the loop starts over with it"
        % (wanted["K"], wanted["Z"], wanted["KT"],
           "K=%s, Z=%s" % (cal.get("K"), cal.get("Z")) if cal.get("KS") == "V" else "none"))
    return 0


def save_settings(port, path) -> int:
    ident, settings = read_unit(port)
    if settings is None:
        print("no answer from a zqclock unit", file=sys.stderr)
        return 1
    now = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    with open(path, "w") as f:
        f.write(format_settings(ident, settings, now))
    print("saved %d settings of unit %s to %s" % (len(settings), ident.get("UID"), path))
    return 0


def load_settings(port, path, log=print, timeout_s=5.0) -> int:
    """Sets what differs (GB last, as the host port follows it), then checks."""
    with open(path) as f:
        text = f.read()
    wanted = parse_settings(text)
    m = re.search(r"^# unit (\S+),", text, re.M)
    ident, current = read_unit(port, timeout_s)
    if current is None:
        log("no answer from a zqclock unit")
        return 1
    if m and m.group(1) != ident.get("UID"):
        log("note: the file was saved from unit %s, this is unit %s" % (m.group(1), ident.get("UID")))
    for key in current:
        if key not in wanted:
            log("%s not in the file: left at %s" % (key, current[key]))
    todo = [k for k in wanted if current.get(k) != wanted[k] and k != "GB"]
    if "GB" in wanted and current.get("GB") != wanted["GB"]:
        todo.append("GB")
    failed = 0
    for key in todo:
        reply = exchange(port, "SET,%s,%s" % (key, wanted[key]))
        if reply is None or reply.get("OK") != "1":
            log("SET %s=%s failed: %s" % (key, wanted[key], "no reply" if reply is None else
                                          ";".join("%s=%s" % kv for kv in reply.items())))
            failed += 1
            continue
        log("set %s=%s (was %s)" % (key, wanted[key], current.get(key, "unknown")))
        if key == "GB":
            port.baudrate = int(wanted["GB"])  # the unit's host port now runs at this rate
            port.reset_input_buffer()
    if not todo:
        log("nothing to change")
    _, now = read_unit(port, timeout_s)
    if now is None:
        log("no answer after the changes")
        return 1
    wrong = [k for k in wanted if k in now and now[k] != wanted[k]]
    for k in wrong:
        log("%s is %s, not %s" % (k, now[k], wanted[k]))
    return 1 if failed or wrong else 0


class Monitor:
    """Turns lines from the port into one record per second."""

    def __init__(self):
        self.identified = False
        self.uid = ""
        self.ident = {}  # FW, CK and HS from 90
        self.current = None  # record being assembled from 91 and 92
        self.diag = {}  # latest 93 and 94 values
        self.replies = []  # command replies (98) not yet taken

    def feed(self, line: str):
        """Returns a finished record (dict) or None."""
        start = line.find("$ZQTXT,")
        if start < 0:
            return None
        parsed = parse_zqtxt(line[start:])
        if parsed is None:
            return None
        text_id, values = parsed
        if text_id == 90:
            if values.get("ID") == SIGNATURE:
                proto = int(values.get("PROTO", "0"))
                if proto > SUPPORTED_PROTO:
                    print("warning: protocol %d is newer than %d" % (proto, SUPPORTED_PROTO), file=sys.stderr)
                if not self.identified:
                    print("identified %s firmware %s, unit %s" % (SIGNATURE, values.get("FW"), values.get("UID")),
                          file=sys.stderr)
                self.identified = True
                self.uid = values.get("UID", "")
                self.ident = {"FW": values.get("FW", ""), "CK": values.get("CK", ""), "HS": values.get("HS", "")}
            return None
        if not self.identified:
            return None  # could be another ZQ device
        if text_id == 91:
            self.current = dict(values)
        elif text_id == 92 and self.current is not None:
            record = {"host_time_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="milliseconds"),
                      "uid": self.uid}
            record.update(self.ident)
            record.update(self.current)
            record.update(values)
            record.update(self.diag)
            self.current = None
            return record
        elif text_id == 98:
            self.replies.append(values)
        elif text_id in (89, 93, 94, 95, 96, 97, 99):
            self.diag.update(values)  # repeated in every row until they change
        return None


# ---------------------------------------------------------------- sweep

def parse_sweep(spec: str):
    """PWM values from "2000:62000:10000" (start:stop:step, stop included if
    hit) or "2000,12000,..."; "hold" keeps the PWM where the loop left it."""
    if spec == "hold":
        return [None]
    if ":" in spec:
        start, stop, step = (int(v) for v in spec.split(":"))
        if step == 0:
            raise ValueError("step 0")
        values = list(range(start, stop + (1 if step > 0 else -1), step))
    else:
        values = [int(v) for v in spec.split(",")]
    if not values or any(v < 0 or v > 65535 for v in values):
        raise ValueError("PWM values must be 0..65535")
    return values


class Sweep:
    """Opens the loop, sets each PWM value for `dwell` seconds, closes the loop.

    Driven by the logger: step() with each finished record (one per second)
    and the command replies (98) seen since; it returns the commands to send.
    Times are counted with C, the unit's second counter, so a slow or busy
    host does not shorten a step. Waits first until the unit has been locked
    for `wait_locked` seconds (S=L, L >= wait_locked; 0: start at once).
    """

    REPLY_TIMEOUT = 5  # s without the reply: send again
    RETRIES = 3

    def __init__(self, values, dwell, wait_locked, log=print, name="sweep"):
        self.name = name
        self.values = list(values)
        self.dwell = dwell
        self.wait_locked = wait_locked
        self.log = log
        self.state = "wait"  # wait, cmd (reply pending), dwell, done, failed
        self.pending = None  # (command text, C when sent, tries)
        self.index = -1  # current position in values
        self.until = None  # C at which the current value ends
        self.last_c = None

    def _send(self, text, c, tries=1):
        self.pending = (text, c, tries)
        self.state = "cmd"
        return [text]

    def _next(self, c):
        """Command for the next step after the previous one was confirmed."""
        self.index += 1
        if self.index < len(self.values):
            v = self.values[self.index]
            if v is None:  # hold: nothing to set
                return self._next_dwell(c)
            return self._send("EFC,%d" % v, c)
        if self.index == len(self.values):
            return self._send("LOOP,AUTO", c)
        self.state = "done"
        self.log("%s done, loop closed" % self.name)
        return []

    def _next_dwell(self, c):
        self.state = "dwell"
        self.until = c + self.dwell
        v = self.values[self.index]
        self.log("%s step %d/%d: PWM %s for %d s" % (self.name, self.index + 1, len(self.values),
                                                         "held" if v is None else v, self.dwell))
        return []

    def step(self, record, replies):
        """Returns a list of command texts to send now."""
        if self.state in ("done", "failed"):
            return []
        c = num(record.get("C"), int)
        if c is None:
            return []
        restarted = self.last_c is not None and c < self.last_c
        self.last_c = c
        if restarted and self.state != "wait":
            self.log("%s stopped: the unit restarted (C went back)" % self.name)
            self.state = "failed"
            return []  # a restarted unit runs its loop anyway
        if self.state == "wait":
            locked = num(record.get("L"), int) or 0
            if self.wait_locked == 0 or (record.get("S") == "L" and locked >= self.wait_locked):
                self.log("%s start: loop opened" % self.name)
                return self._send("LOOP,MANUAL", c)
            return []
        if self.state == "dwell":
            if c >= self.until:
                return self._next(c)
            return []
        # state cmd: look for the reply to the pending command
        text, sent, tries = self.pending
        word = text.split(",")[0]
        for r in replies:
            if r.get("CMD") != word:
                continue
            if r.get("OK") == "1":
                self.pending = None
                if word == "LOOP" and text.endswith("MANUAL"):
                    return self._next(c)
                if word == "EFC":
                    return self._next_dwell(c)
                return self._next(c)  # LOOP,AUTO confirmed
            return self._fail("%s answered %s" % (text, ";".join("%s=%s" % kv for kv in r.items())), c)
        if c - sent >= self.REPLY_TIMEOUT:
            if tries >= self.RETRIES:
                return self._fail("no reply to %s" % text, c)
            return self._send(text, c, tries + 1)
        return []

    def _fail(self, why, c):
        self.state = "failed"
        if self.pending and self.pending[0] == "LOOP,AUTO":
            self.log("%s stopped: %s; check that the loop is closed" % (self.name, why))
            return []
        self.log("%s stopped: %s; sending LOOP,AUTO (reply not checked)" % (self.name, why))
        return ["LOOP,AUTO"]

    def abort(self):
        """Commands to send when the logger stops during the sweep."""
        return ["LOOP,AUTO"] if self.state in ("cmd", "dwell") else []


class LogFor:
    """A plan stage that only logs, for `seconds` of the unit's second counter."""

    def __init__(self, seconds, log=print, name="logging"):
        self.seconds = seconds
        self.log = log
        self.name = name
        self.state = "wait"
        self.until = None
        self.last_c = None

    def step(self, record, replies):
        c = num(record.get("C"), int)
        if c is None:
            return []
        if self.last_c is not None and c < self.last_c:
            self.log("%s: the unit restarted (C went back)" % self.name)
            self.state = "failed"
            return []
        self.last_c = c
        if self.until is None:
            self.until = c + self.seconds
            self.state = "dwell"
            self.log("%s for %d s" % (self.name, self.seconds))
        if c >= self.until:
            self.state = "done"
            self.log("%s done" % self.name)
        return []

    def abort(self):
        return []


class Plan:
    """Stages run one after the other (Sweep, LogFor); same interface as a stage."""

    def __init__(self, stages, log=print):
        self.stages = list(stages)
        self.log = log
        self.index = 0
        self.state = "wait" if self.stages else "done"

    def step(self, record, replies):
        if self.state in ("done", "failed"):
            return []
        stage = self.stages[self.index]
        cmds = stage.step(record, replies)
        if stage.state == "failed":
            self.state = "failed"
        elif stage.state == "done":
            self.index += 1
            if self.index == len(self.stages):
                self.state = "done"
        else:
            self.state = "running"
        return cmds

    def abort(self):
        return self.stages[self.index].abort() if self.state not in ("done", "failed") else []


SETTINGS_KEYS = ["UO", "DF", "CT", "PO", "PF", "TM", "GB", "SO", "QM", "RM", "GT"]


def format_calibration(ident, cal, saved_utc):
    """The calibration file (see save_calibration)."""
    lines = ["# zqclock calibration (tools/zqclock_log.py --save-calibration)",
             "# unit %s, firmware %s, %s MHz, saved %s" % (ident.get("UID", "?"), ident.get("FW", "?"),
                                                          ident.get("CK", "?"), saved_utc),
             "# The calibration belongs to the board (OCXO and EFC circuit), not to the",
             "# MCU whose unit ID is given above: label the file with the board.",
             "# restore with: tools/zqclock_log.py <port> --load-calibration <this file>",
             "# KF=format, K=EFC slope ppt per PWM step, Z=PWM for nominal frequency,",
             "# KT=EFC settling time s (as in status sentence 97, doc/firmware.md)"]
    lines += ["%s=%s" % (k, cal.get(k, "")) for k in CAL_KEYS]
    return "\n".join(lines) + "\n"


def utc_now():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


class Records:
    """Settings and calibration files of a characterisation, from what the logger sees:
    <base>-settings.txt and <base>-calibration.txt as soon as they are known (the
    calibration once it is valid), and with final=True <base>-settings-end.txt and
    <base>-calibration-end.txt if they differ (Z moves while locked, see doc/operation.md)."""

    def __init__(self, base, log):
        self.base = base
        self.log = log
        self.saved_settings = None
        self.saved_cal = None

    def update(self, monitor, final=False):
        ident = {"UID": monitor.uid, "FW": monitor.ident.get("FW", ""), "CK": monitor.ident.get("CK", ""),
                 "HS": monitor.ident.get("HS", "")}
        d = monitor.diag
        settings = {k: d[k] for k in SETTINGS_KEYS if k in d}
        end = "-end" if final and self.saved_settings is not None else ""
        if len(settings) == len(SETTINGS_KEYS) and settings != self.saved_settings and (final or self.saved_settings is None):
            with open(self.base + "-settings%s.txt" % end, "w") as f:
                f.write(format_settings(ident, settings, utc_now()))
            self.saved_settings = settings
            self.log("settings saved to %s-settings%s.txt" % (self.base, end))
        cal = {k: d.get(k, "") for k in CAL_KEYS}
        end = "-end" if final and self.saved_cal is not None else ""
        if d.get("KS") == "V" and all(cal.values()) and cal != self.saved_cal and (final or self.saved_cal is None):
            with open(self.base + "-calibration%s.txt" % end, "w") as f:
                f.write(format_calibration(ident, cal, utc_now()))
            self.saved_cal = cal
            self.log("calibration saved to %s-calibration%s.txt (K=%s, Z=%s)" % (self.base, end, cal["K"], cal["Z"]))


# ---------------------------------------------------------------- evaluation

LOOP_STATES = "ATLH"


def num(value, conv=float):
    """Number from a CSV field, None if empty or malformed."""
    try:
        return conv(value)
    except (TypeError, ValueError):
        return None


def load_runs(paths):
    """Rows of the CSV files, split into runs where C restarts or the unit changes."""
    runs, last_c, last_uid = [], None, None
    for path in paths:
        with open(path, newline="") as fh:
            for row in csv.DictReader(fh):
                c = num(row.get("C"), int)
                if c is None:
                    continue
                if last_c is None or c <= last_c or row.get("uid") != last_uid:
                    runs.append([])
                runs[-1].append(row)
                last_c, last_uid = c, row.get("uid")
    return runs


def polyfit(xs, ys, deg):
    """Least-squares polynomial coefficients [a0, a1, ...] (deg <= 2), None if singular."""
    n = deg + 1
    m = [[sum(x ** (i + j) for x in xs) for j in range(n)] + [sum(y * x ** i for x, y in zip(xs, ys))]
         for i in range(n)]
    for col in range(n):  # Gauss-Jordan with partial pivoting
        piv = max(range(col, n), key=lambda r: abs(m[r][col]))
        if abs(m[piv][col]) < 1e-12:
            return None
        m[col], m[piv] = m[piv], m[col]
        for r in range(n):
            if r != col:
                f = m[r][col] / m[col][col]
                m[r] = [a - f * b for a, b in zip(m[r], m[col])]
    return [m[i][n] / m[i][i] for i in range(n)]


def adev(x_ns, tau):
    """Overlapping Allan deviation at tau seconds from 1 s phase samples in ns."""
    n = len(x_ns) - 2 * tau
    if n < 10:
        return None
    s = sum((x_ns[i + 2 * tau] - 2 * x_ns[i + tau] + x_ns[i]) ** 2 for i in range(n))
    return (s / (2.0 * n)) ** 0.5 / tau * 1e-9


def segments(rows, label):
    """Consecutive rows with the same label: [(label, first row index, last row index)]."""
    out = []
    for i, r in enumerate(rows):
        lab = label(r)
        if out and out[-1][0] == lab:
            out[-1][2] = i
        else:
            out.append([lab, i, i])
    return out


def duration(s):
    s = int(round(s))
    return "%d:%02d:%02d" % (s // 3600, s // 60 % 60, s % 60) if s >= 3600 else "%d:%02d" % (s // 60, s % 60)


def moving_mean(values, n):
    out, acc = [], 0.0
    for i, v in enumerate(values):
        acc += v
        if i >= n:
            acc -= values[i - n]
        out.append(acc / min(i + 1, n))
    return out


def evaluate_run(rows, out):
    first, last = rows[0], rows[-1]
    c0, c1 = int(first["C"]), int(last["C"])
    p = lambda *a: print(*a, file=out)
    p("## Unit %s, firmware %s, %s MHz, from %s" % (first.get("uid") or "?", first.get("FW") or "?",
                                                    first.get("CK") or "?", first.get("host_time_utc") or "?"))
    lost = sum(1 for a, b in zip(rows, rows[1:]) if int(b["C"]) - int(a["C"]) > 1)
    p("")
    causes = {"P": "power-on", "W": "WATCHDOG (a firmware fault, please report)", "S": "restart by the firmware (10 MHz returned, or factory reset)",
              "X": "reset pin or programmer", "L": "low-power", "U": "unknown"}
    rc = next((r.get("RC") for r in rows if r.get("RC")), None)
    p("C %d to %d (%s), %d rows, %d gaps in the log%s" % (
        c0, c1, duration(c1 - c0), len(rows), lost,
        "; logged from power-up" if c0 <= 60 else "; not logged from power-up (C starts at %d)" % c0))
    if rc:
        p("Started by: %s." % causes.get(rc, rc))
    cf = max((int(r["CF"]) for r in rows if (r.get("CF") or "").isdigit()), default=0)
    if cf:
        p("10 MHz clock failures since power-up: %d%s." % (cf, " or more" if cf >= 9 else ""))

    # State sequence, with the calibration stage while calibrating
    def label(r):
        return "C/" + (r.get("KS") or "?") if r["S"] == "C" else r["S"]

    names = {"W": "wait for GPS", "C/C": "calibration: coarse", "C/W": "calibration: warm-up gate",
             "C/F": "calibration: fine", "A": "acquire", "T": "tracking", "L": "locked", "H": "holdover",
             "M": "manual EFC"}
    segs = segments(rows, label)
    p("")
    p("| From C | Duration | State |")
    p("|---|---|---|")
    for lab, i, j in segs[:40]:
        p("| %s | %s | %s |" % (rows[i]["C"], duration(int(rows[j]["C"]) - int(rows[i]["C"]) + 1), names.get(lab, lab)))
    if len(segs) > 40:
        p("| ... | | %d more |" % (len(segs) - 40))
    first_l = next((int(r["C"]) for r in rows if r["S"] == "L"), None)
    p("")
    p("First lock at C = %s; %d lock losses; %.0f %% of the rows locked." % (
        first_l, sum(1 for a, b in zip(segs, segs[1:]) if a[0] == "L"),
        100.0 * sum(1 for r in rows if r["S"] == "L") / len(rows)))

    # Calibration
    cal = [r for r in rows if r.get("KS") == "V" and r.get("K")]
    errors = sorted({r.get("KE") for r in rows if r.get("KE") not in (None, "", "0")})
    if cal:
        r = cal[-1]
        p("Calibration: K = %s ppt per PWM step, PWM for nominal frequency Z = %s, EFC settling %s s." % (
            r["K"], r["Z"], r["KT"]))
    else:
        p("Calibration: none reported (sentence 97 missing or no valid calibration).")
    failures = max((int(r["KN"]) for r in rows if (r.get("KN") or "").isdigit()), default=0)
    if errors or failures:
        p("Calibration errors seen: %s; %d failed calibration(s) (KN, highest value since a start-up; "
          "see the codes under Operation in doc/firmware.md)." % (", ".join(errors) or "none", failures))

    # Warm-up after power-up, from the loop's frequency estimate
    warm_until = 0
    loop = [(int(r["C"]), num(r["F"])) for r in rows if r["S"] in LOOP_STATES and num(r.get("F")) is not None]
    locked = [(int(r["C"]), num(r["F"]), num(r["X"])) for r in rows if r["S"] == "L" and num(r.get("F")) is not None]
    if c0 <= 60 and len(loop) > 120:
        p("")
        p("### Warm-up (F: OCXO offset at the calibrated PWM, ppb)")
        final = sorted(f for _, f, _ in locked[-600:])[len(locked[-600:]) // 2] if len(locked) >= 60 else None
        smooth = moving_mean([f for _, f in loop], 60)
        p("")
        p("| Minutes after power-up | F (60 s mean) |" + (" F - final |" if final is not None else ""))
        p("|---|---|" + ("---|" if final is not None else ""))
        for minutes in (2, 5, 10, 15, 20, 30, 45, 60, 90, 120, 180, 240):
            k = next((i for i, (c, _) in enumerate(loop) if c >= minutes * 60), None)
            if k is None:
                break
            if loop[k][0] > minutes * 60 + 60:
                continue  # the loop was not running yet (or not at that time)
            p("| %d | %+.1f |" % (minutes, smooth[k]) + (" %+.1f |" % (smooth[k] - final) if final is not None else ""))
        if final is not None:
            p("")
            p("Final F %+.2f ppb (median of the last locked 10 min)." % final)
            for limit in (10.0, 1.0):
                outside = [c for (c, _), f in zip(loop, smooth) if abs(f - final) > limit]
                p("Within %g ppb of it from %s after power-up." % (
                    limit, duration(outside[-1] + 1) if outside else "the start of the loop"))
                if outside:
                    warm_until = outside[-1] + 1 + 7200  # the trend below: 2 h later, the tail of the warm-up
                    # would bend it (1.5 ppb left at the 1 ppb point halve a 1 ppb/day trend over 14 h)
    elif c0 <= 60:
        p("No loop operation after power-up in this run: no warm-up curve.")

    # Locked operation
    if len(locked) >= 600:
        xs = [x for _, _, x in locked if x is not None]
        p("")
        p("### Locked")
        p("")
        p("Time error X while locked: RMS %.2f ns, max |X| %.1f ns over %s; T = %s s." % (
            (sum(x * x for x in xs) / len(xs)) ** 0.5, max(abs(x) for x in xs), duration(len(xs)),
            rows[-1]["T"] if rows[-1]["S"] == "L" else "?"))
        late = [(c, f) for c, f, _ in locked if c >= warm_until]
        if late and late[-1][0] - late[0][0] >= 6 * 3600:
            fit = polyfit([(c - late[0][0]) / 86400.0 for c, _ in late], [f for _, f in late], 1)
            if fit:
                p("Frequency trend while locked%s: %+.2f ppb/day over %s (aging and temperature together)." % (
                    " from 2 h after the warm-up" if warm_until else "", fit[1], duration(late[-1][0] - late[0][0])))

    # Manual EFC: settled frequency per PWM value, and free-running stretches
    manual = [lab for lab in segments(rows, lambda r: (r["S"], r["P"])) if lab[0][0] == "M"]
    settle = num(cal[-1]["KT"], int) if cal else 20
    points = []
    for (_, pwm), i, j in manual:
        if int(rows[j]["C"]) - int(rows[i]["C"]) >= max(settle or 20, 10) + 60:
            f = num(rows[j]["F"])
            if f is not None:
                points.append((int(pwm), f))
    if points:
        p("")
        p("### EFC curve (manual EFC, settled F at each PWM value)")
        p("")
        p("| PWM | F ppb |")
        p("|---|---|")
        for pwm, f in sorted(points):
            p("| %d | %+.3f |" % (pwm, f))
        xs, ys = [(pwm - 32768) / 1000.0 for pwm, _ in points], [f for _, f in points]
        lin = polyfit(xs, ys, 1) if len({pwm for pwm, _ in points}) >= 2 else None
        if lin:
            p("")
            p("Straight line: K = %+.3f ppt per PWM step, zero offset at PWM %.0f." % (
                lin[1], 32768 - lin[0] / lin[1] * 1000))
        quad = polyfit(xs, ys, 2) if len({pwm for pwm, _ in points}) >= 3 else None
        if quad and lin:
            # slope(p) = a1 + 2 a2 p (p in 1000 steps from 32768): relative change from mid to either end
            curv = 2 * quad[2] * 32.768 / quad[1]
            p("Curvature: the slope changes by %+.1f %% from the middle to the upper end of the range "
              "(the simulator's nonlinearity)." % (100 * curv))
    for (_, pwm), i, j in manual:
        # longest piece without lost lines and without phase jumps (resyncs)
        pieces, piece = [], []
        for r in rows[i:j + 1]:
            c, x = int(r["C"]), num(r["X"])
            if x is None or (piece and (c != piece[-1][0] + 1 or abs(x - piece[-1][1]) > 1000)):
                pieces.append(piece)
                piece = []
            if x is not None:
                piece.append((c, x))
        pieces.append(piece)
        best = max(pieces, key=len)
        if len(best) < 3600:
            continue
        cs, seg = [c for c, _ in best], [x for _, x in best]
        t = [(c - cs[0]) / 3600.0 for c in cs]
        fit = polyfit(t, seg, 2)
        p("")
        p("### Free running at PWM %s for %s" % (pwm, duration(len(seg))))
        if fit:
            p("")
            p("Frequency %+.3f ppb at the start, drift %+.2f ppb/day (fit to X)." % (
                fit[1] / 3600.0, 2 * fit[2] / 3600.0 ** 2 * 86400))
        p("")
        p("| tau s | ADEV (includes the GPS PPS noise) |")
        p("|---|---|")
        for tau in (1, 10, 100, 1000, 10000):
            a = adev(seg, tau)
            if a is not None:
                p("| %d | %.2e |" % (tau, a))
    p("")


def evaluate(paths, out=sys.stdout) -> int:
    runs = load_runs(paths)
    if not runs:
        print("no rows", file=sys.stderr)
        return 1
    print("# zqclock log evaluation: %s" % ", ".join(paths), file=out)
    print("", file=out)
    for rows in runs:
        evaluate_run(rows, out)
    return 0


def selftest() -> int:
    # Sentences as produced by the firmware (see test/test_status.c)
    lines = [
        "$ZQTXT,01,01,91,S=L;X=12.3;F=-1.234;P=50012;T=300;C=86400*00",  # before identification: ignored
        "$ZQTXT,01,01,90,ID=other/device;PROTO=1*00",  # wrong checksum and foreign: ignored
        "$GPGGA,092750.000,5321.6802,N,00630.3372,W,1,8,1.03,61.7,M,55.2,M,,*76",
        "$ZQTXT,01,01,90,ID=ksjh/zqclock;PROTO=1;FW=1.0-dev;UID=3A7F21C4;CK=70;HS=B*40",
        "$ZQTXT,01,01,93,O=3;R=0;E=7;M=42;RC=P;CF=0*31",
        "$ZQTXT,01,01,96,B=9600;BS=2;HD=5;GO=0;HO=1*38",
        "$ZQTXT,01,01,89,TC=31.27;VD=3301.4*5E",
        "\ufffdb\r\x01\x10\x00$ZQTXT,01,01,94,QS=-1;QE=-10521;QC=3600;QA=0*42",  # behind a UBX frame
        "$ZQTXT,01,01,91,S=L;X=12.3;F=-1.234;P=50012;T=300;C=86400*00",
        "$ZQTXT,02,01,99,UO=0;DF=yy-mm-dd;CT=80;PO=0.0;PF=100*4C",  # settings, two parts
        "$ZQTXT,02,02,99,TM=300;GB=9600;SO=1;QM=AUTO;RM=GNSS;GT=AUTO*7C",
        "$ZQTXT,01,01,92,N=12;Q=1;L=3600;H=0;RF=P;V=23;EL=-1*7F",
    ]
    m = Monitor()
    records = [r for r in (m.feed(l) for l in lines) if r]
    ok = (len(records) == 1 and records[0]["S"] == "L" and records[0]["X"] == "12.3" and records[0]["C"] == "86400" and records[0]["F"] == "-1.234"
          and records[0]["N"] == "12" and records[0]["M"] == "42" and records[0]["QS"] == "-1" and records[0]["uid"] == "3A7F21C4"
          and records[0]["RC"] == "P" and records[0]["CF"] == "0" and records[0]["EL"] == "-1" and records[0]["B"] == "9600" and records[0]["HD"] == "5"
          and records[0]["TC"] == "31.27" and records[0]["VD"] == "3301.4"
          and records[0]["PF"] == "100" and records[0]["GT"] == "AUTO" and records[0]["TM"] == "300"
          and id_query() == b"$CCZQQ,TXT*%s\r\n" % checksum("CCZQQ,TXT").encode()
          and command("LOOP,MANUAL") == b"$ZQCMD,LOOP,MANUAL*%s\r\n" % checksum("ZQCMD,LOOP,MANUAL").encode())
    print("selftest", "OK" if ok else "FAILED", records)
    return ((0 if ok else 1) | selftest_evaluate() | selftest_command() | selftest_list() | selftest_line_limit() | selftest_baud() | selftest_sweep() | selftest_settings()
            | selftest_calibration() | selftest_plan() | zqclock_receiver.selftest())


class FakePort:
    """Answers commands like the firmware: RECAL/RESET first with a token."""

    def __init__(self):
        self.out = []
        self.sent = []

    def _txt(self, text):
        body = "ZQTXT,01,01,98," + text
        return ("$%s*%s\r\n" % (body, checksum(body))).encode("ascii")

    def write(self, data):
        self.sent.append(data)
        line = data.decode("ascii").strip()
        fields = line[1:line.index("*")].split(",")
        word = fields[1]
        self.out.append(b"$GPGGA,unrelated*00\r\n")  # receiver traffic in between
        if word in ("RECAL", "RESET") and len(fields) == 2:
            self.out.append(self._txt("CMD=%s;CONF=1A2B" % word))
        elif word in ("RECAL", "RESET"):
            self.out.append(self._txt("CMD=%s;%s" % (word, "OK=1" if fields[2] == "1A2B" else "ERR=TOKEN")))
        elif word == "EFC":
            self.out.append(self._txt("CMD=EFC;ERR=STATE"))
        else:
            self.out.append(self._txt("CMD=%s;OK=1" % word))

    def readline(self):
        return self.out.pop(0) if self.out else b""


def selftest_list() -> int:
    text = command_list()
    checks = {
        "every key listed": all(("\n    %s " % k) in text for k in SETTING_KEYS),
        "SET checked": all(_refused(c) == bad for c, bad in (("SET,TM,600", False), ("SET,TM,500", True),
                                                            ("SET,XX,1", True), ("SET,TM", True),
                                                            ("LOOP,MANUAL", False), ("SET,PO,-0.5", False))),
    }
    bad = [k for k, v in checks.items() if not v]
    print("selftest list", "OK" if not bad else "FAILED: %s" % bad)
    return 1 if bad else 0


def _refused(cmd) -> bool:
    try:
        check_command(cmd)
        return False
    except ValueError:
        return True


def selftest_command() -> int:
    import contextlib
    import io
    checks = {}
    with contextlib.redirect_stdout(io.StringIO()):
        p = FakePort()
        checks["ok"] = run_command(p, "LOOP,MANUAL", False, 0.2) == 0
        p = FakePort()
        checks["error"] = run_command(p, "EFC,100", False, 0.2) == 1
        p = FakePort()
        checks["token only"] = run_command(p, "RECAL", False, 0.2) == 1 and len(p.sent) == 1
        p = FakePort()
        checks["confirmed"] = (run_command(p, "RESET", True, 0.2) == 0 and len(p.sent) == 2
                               and p.sent[1] == command("RESET,1A2B"))
        p = FakePort()
        p.write = lambda data: None  # no reply at all
        with contextlib.redirect_stderr(io.StringIO()):
            checks["timeout"] = run_command(p, "LOOP,AUTO", False, 0.2) == 1
    bad = [k for k, v in checks.items() if not v]
    print("selftest command", "OK" if not bad else "FAILED: %s" % bad)
    return 1 if bad else 0


class FakeUnit:
    """Answers queries and SET like the firmware, at its own baud rate."""

    ALLOWED = {"UO": None, "DF": {"dd/mm/yy", "mm/dd/yy", "yy/mm/dd", "dd.mm.yy", "yy-mm-dd", "yyyymmdd"},
               "CT": None, "PO": None, "PF": {"10", "100", "200", "500", "IRIGH"},
               "TM": {"60", "120", "300", "600", "1200", "2400", "3600"},
               "GB": {"9600", "19200", "38400", "57600", "115200", "230400", "460800"}, "SO": {"0", "1"},
               "QM": {"AUTO", "OFF"}, "RM": {"GNSS", "PPS"}, "GT": {"AUTO", "LISTEN"}}

    def __init__(self, uid="3A7F21C4"):
        self.uid = uid
        self.settings = {"UO": "0", "DF": "yy-mm-dd", "CT": "80", "PO": "0.0", "PF": "100",
                         "TM": "300", "GB": "9600", "SO": "1", "QM": "AUTO", "RM": "GNSS", "GT": "AUTO"}
        self.unit_baud = 9600
        self.baudrate = 9600  # the host side, set by load_settings
        self.out = []
        self.sets = []
        self.cal = {"KS": "V", "K": "12.345", "Z": "32768", "KT": "40", "KE": "0", "KN": "0", "KF": "1"}
        self.pending = None  # (arguments, token) of an unconfirmed CAL
        self.cal_writes = 0

    def _txt(self, total, part, tid, text):
        body = "ZQTXT,%02d,%02d,%02d,%s" % (total, part, tid, text)
        return ("$%s*%s\r\n" % (body, checksum(body))).encode("ascii")

    def _emit(self, line):
        # what the host reads: garbage unless both sides use the same rate
        self.out.append(line if self.baudrate == self.unit_baud else b"\xff\x00\xfe\r\n")

    def write(self, data):
        if self.baudrate != self.unit_baud:
            return  # the unit does not understand it
        body = data.decode("ascii").strip()[1:].split("*")[0]
        f = body.split(",")
        keys = list(self.settings)
        if body == "CCZQQ,TXT":
            self._emit(self._txt(1, 1, 90, "ID=ksjh/zqclock;PROTO=1;FW=1.0-dev;UID=%s;CK=70;HS=B" % self.uid))
        elif body == "CCZQQ,CFG":
            for part, ks in ((1, keys[:5]), (2, keys[5:])):
                self._emit(self._txt(2, part, 99, ";".join("%s=%s" % (k, self.settings[k]) for k in ks)))
        elif body == "CCZQQ,CAL":
            self._emit(self._txt(1, 1, 97, ";".join("%s=%s" % kv for kv in self.cal.items())))
        elif f[:2] == ["ZQCMD", "CAL"] and len(f) in (6, 7):
            args = f[2:6]
            if args[0] != self.cal["KF"]:
                self._emit(self._txt(1, 1, 98, "CMD=CAL;ERR=FORMAT"))
            elif len(f) == 6:
                self.pending = (args, "1A2B")
                self._emit(self._txt(1, 1, 98, "CMD=CAL;CONF=1A2B"))
            elif self.pending and self.pending == (args, f[6]):
                self.pending = None
                self.cal.update({"KS": "V", "K": args[1], "Z": args[2], "KT": args[3], "KE": "0"})
                self.cal_writes += 1
                self._emit(self._txt(1, 1, 98, "CMD=CAL;OK=1"))
            else:
                self.pending = None
                self._emit(self._txt(1, 1, 98, "CMD=CAL;ERR=TOKEN"))
        elif f[:2] == ["ZQCMD", "SET"] and len(f) == 4:
            key, value = f[2], f[3]
            self.sets.append((key, value))
            if key not in self.ALLOWED:
                self._emit(self._txt(1, 1, 98, "CMD=SET;ERR=KEY"))
            elif self.ALLOWED[key] is not None and value not in self.ALLOWED[key]:
                self._emit(self._txt(1, 1, 98, "CMD=SET;ERR=ARG"))
            else:
                self.settings[key] = value
                self._emit(self._txt(1, 1, 98, "CMD=SET;OK=1"))
                if key == "GB":
                    self.unit_baud = int(value)  # after the reply, like the firmware

    def readline(self):
        return self.out.pop(0) if self.out else b""

    def reset_input_buffer(self):
        self.out = []


def selftest_line_limit() -> int:
    import io

    class Endless(io.RawIOBase):
        # A unit at 9600 seen at 115200: data without pause or line end
        count = 0

        def readable(self):
            return True

        def readinto(self, b):
            self.count += len(b)
            if self.count > 100 * LINE_MAX:
                raise RuntimeError("readline does not return")
            b[:] = b"\x80" * len(b)
            return len(b)

    class Port(LineLimit, Endless):
        baudrate = 115200

        def reset_input_buffer(self):
            pass

        def write(self, data):
            return len(data)

    port = Port()
    checks = {"line limit": len(port.readline()) == LINE_MAX,
              "timeout holds": read_sentences(port, {90: 1}, 0.0) is None}
    failed = [k for k, ok in checks.items() if not ok]
    if failed:
        print("selftest line limit FAILED:", failed)
        return 1
    print("selftest line limit OK")
    return 0


def selftest_baud() -> int:
    checks = {}
    unit = FakeUnit()
    unit.unit_baud = 57600
    checks["found"] = find_baud(unit, 0.05) == 57600 and unit.baudrate == 57600
    unit = FakeUnit()
    checks["default first"] = find_baud(unit, 0.05) == 9600
    unit = FakeUnit()
    unit.unit_baud = 4800  # not a rate of the search
    checks["none"] = find_baud(unit, 0.05) is None
    bad = [k for k, v in checks.items() if not v]
    print("selftest baud", "OK" if not bad else "FAILED: %s" % bad)
    return 1 if bad else 0


def selftest_settings() -> int:
    import os
    import tempfile
    checks = {}
    quiet = lambda s: None
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "unit.txt")
        unit = FakeUnit()
        unit.settings.update({"PF": "IRIGH", "TM": "1200", "GB": "38400", "GT": "LISTEN"})
        unit.unit_baud = unit.baudrate = 38400
        import contextlib
        import io
        with contextlib.redirect_stdout(io.StringIO()):
            checks["save"] = save_settings(unit, path) == 0
        text = open(path).read()
        checks["file"] = ("PF=IRIGH\n" in text and "GB=38400\n" in text and "# unit 3A7F21C4," in text
                          and list(parse_settings(text)) == list(unit.settings))
        saved = dict(unit.settings)

        # Another unit at defaults and 9600: everything that differs is set, GB last
        other = FakeUnit(uid="0000BEEF")
        notes = []
        checks["load"] = load_settings(other, path, log=notes.append) == 0
        checks["values"] = other.settings == saved
        checks["only differences, GB last"] = ([k for k, _ in other.sets] == ["PF", "TM", "GT", "GB"])
        checks["follows baud"] = other.baudrate == 38400
        checks["other unit noted"] = any("0000BEEF" in n for n in notes)

        # Loading again changes nothing
        other.sets = []
        checks["idempotent"] = load_settings(other, path, log=quiet) == 0 and other.sets == []

        # A rejected value and an unknown key: reported, the rest is set, exit 1
        with open(path, "a") as f:
            f.write("# a note of the user\nXY=1\n")
        text = open(path).read().replace("TM=1200", "TM=1000")
        open(path, "w").write(text)
        third = FakeUnit()
        notes = []
        checks["errors"] = (load_settings(third, path, log=notes.append) == 1 and third.settings["PF"] == "IRIGH"
                            and any("TM=1000" in n for n in notes) and any("XY=1" in n for n in notes))

    for bad in ("TM 600", "tm=600", "TM=", "TM=600\nTM=300", "PF=IRIG H"):
        try:
            parse_settings(bad)
            checks["rejects %r" % bad] = False
        except ValueError:
            pass
    checks["comments"] = parse_settings("# x\n\n  TM=600  \nUO=+2\n") == {"TM": "600", "UO": "+2"}

    silent = FakeUnit()
    silent.write = lambda data: None
    checks["no unit"] = load_settings(silent, os.devnull, log=quiet, timeout_s=0.2) == 1

    bad = [k for k, v in checks.items() if not v]
    print("selftest settings", "OK" if not bad else "FAILED: %s" % bad)
    return 1 if bad else 0


def selftest_calibration() -> int:
    import contextlib
    import io
    import os
    import tempfile
    checks = {}
    quiet = lambda s: None
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "board-a.cal")
        old = FakeUnit(uid="11111111")
        old.cal.update({"K": "-9.876", "Z": "41000", "KT": "80"})
        with contextlib.redirect_stdout(io.StringIO()):
            checks["save"] = save_calibration(old, path) == 0
        text = open(path).read()
        checks["file"] = (parse_settings(text) == {"KF": "1", "K": "-9.876", "Z": "41000", "KT": "80"}
                          and "# unit 11111111," in text)

        new = FakeUnit(uid="22222222")  # a new MCU on the same board
        notes = []
        checks["load"] = load_calibration(new, path, log=notes.append) == 0
        checks["values"] = (new.cal["K"], new.cal["Z"], new.cal["KT"]) == ("-9.876", "41000", "80")
        checks["new MCU noted"] = any("22222222" in n for n in notes)
        checks["again: nothing written"] = load_calibration(new, path, log=quiet) == 0 and new.cal_writes == 1

        other_format = FakeUnit()
        other_format.cal["KF"] = "2"
        checks["format refused"] = load_calibration(other_format, path, log=quiet) == 1 and other_format.cal_writes == 0

        uncalibrated = FakeUnit()
        uncalibrated.cal.update({"KS": "N", "K": "", "Z": "", "KT": ""})
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            checks["no calibration, no file"] = save_calibration(uncalibrated, os.path.join(d, "x")) == 1
        checks["loads into an uncalibrated unit"] = load_calibration(uncalibrated, path, log=quiet) == 0

        settings_file = os.path.join(d, "settings.txt")
        open(settings_file, "w").write("TM=600\n")
        checks["settings file refused"] = load_calibration(FakeUnit(), settings_file, log=quiet) == 1
    bad = [k for k, v in checks.items() if not v]
    print("selftest calibration", "OK" if not bad else "FAILED: %s" % bad)
    return 1 if bad else 0


def selftest_plan() -> int:
    """A plan against a simulated unit that locks 30 s after the loop is closed."""
    import os
    import tempfile
    checks = {}
    notes = []
    stages = [Sweep([1000, 2000], 10, 50, log=notes.append, name="EFC sweep"),
              Sweep([None], 40, 50, log=notes.append, name="free running"),
              LogFor(25, log=notes.append, name="locked run")]
    plan = Plan(stages, log=notes.append)
    state, locked_since, pwm, inbox, sent, trace = "L", -200, 30000, [], [], []
    for c in range(1, 1000):
        if state == "A" and c - locked_since >= 30:
            state, locked_since = "L", c
        record = {"C": str(c), "S": state, "L": str(c - locked_since if state == "L" else 0), "P": str(pwm)}
        replies, inbox = inbox, []
        for text in plan.step(record, replies):
            sent.append((c, text))
            if text == "LOOP,MANUAL":
                state = "M"
            elif text == "LOOP,AUTO":
                state, locked_since = "A", c
            elif text.startswith("EFC,"):
                pwm = int(text[4:])
            inbox.append({"CMD": text.split(",")[0], "OK": "1"})
        trace.append((c, state, pwm))
        if plan.state in ("done", "failed"):
            break
    texts = [t for _, t in sent]
    checks["order"] = texts == ["LOOP,MANUAL", "EFC,1000", "EFC,2000", "LOOP,AUTO", "LOOP,MANUAL", "LOOP,AUTO"]
    checks["done"] = plan.state == "done"
    # The free-running stage waits for 50 s locked after the sweep closed the loop
    auto1, manual2 = sent[3][0], sent[4][0]
    checks["relock wait"] = manual2 - auto1 >= 30 + 50
    checks["hold length"] = sent[5][0] - sent[4][0] >= 40
    checks["locked run at the end"] = trace[-1][0] - sent[5][0] >= 25
    checks["messages"] = any("free running start" in n for n in notes) and any("locked run done" in n for n in notes)

    # Restart of the unit during the locked run: the plan fails
    plan2 = Plan([LogFor(100, log=lambda s: None)])
    for c in (1, 2, 3, 1):
        plan2.step({"C": str(c)}, [])
    checks["restart fails the plan"] = plan2.state == "failed"
    checks["empty plan"] = Plan([]).state == "done"

    # Settings and calibration files from what the monitor saw
    class M:
        uid = "3A7F21C4"
        ident = {"FW": "1.0-dev", "CK": "70"}
        diag = {"UO": "0", "DF": "yy-mm-dd", "CT": "80", "PO": "0.0", "PF": "100", "TM": "300", "GB": "9600",
                "SO": "1", "QM": "AUTO", "RM": "GNSS", "GT": "AUTO", "KS": "N", "K": "", "Z": "", "KT": "", "KF": "1"}
    with tempfile.TemporaryDirectory() as d:
        base = os.path.join(d, "unit")
        rec = Records(base, lambda s: None)
        rec.update(M)
        checks["settings at start"] = parse_settings(open(base + "-settings.txt").read())["TM"] == "300"
        checks["no calibration yet"] = not os.path.exists(base + "-calibration.txt")
        M.diag.update({"KS": "V", "K": "24.471", "Z": "36430", "KT": "40"})
        M.diag["TM"] = "600"
        rec.update(M)
        checks["calibration once valid"] = parse_settings(open(base + "-calibration.txt").read())["K"] == "24.471"
        checks["settings kept until the end"] = parse_settings(open(base + "-settings.txt").read())["TM"] == "300"
        M.diag["Z"] = "36433"
        rec.update(M, final=True)
        checks["start files kept"] = (parse_settings(open(base + "-settings.txt").read())["TM"] == "300"
                                      and parse_settings(open(base + "-calibration.txt").read())["Z"] == "36430")
        checks["end files"] = (parse_settings(open(base + "-settings-end.txt").read())["TM"] == "600"
                               and parse_settings(open(base + "-calibration-end.txt").read())["Z"] == "36433")
        rec2 = Records(os.path.join(d, "same"), lambda s: None)
        rec2.update(M)
        rec2.update(M, final=True)
        checks["no end files without change"] = not os.path.exists(os.path.join(d, "same-settings-end.txt"))
    bad = [k for k, v in checks.items() if not v]
    print("selftest plan", "OK" if not bad else "FAILED: %s" % bad)
    return 1 if bad else 0


def selftest_sweep() -> int:
    """Runs Sweep against a simulated unit that answers each command one second later."""
    checks = {}

    def run(values, dwell, wait_locked, answer, seconds, start_c=1, restart_at=None):
        sweep = Sweep(values, dwell, wait_locked, log=lambda s: None)
        sent, inbox, pwm_log = [], [], []
        state, pwm, c = "L", 30000, start_c
        for t in range(seconds):
            if restart_at is not None and t == restart_at:
                c, state = 1, "W"
            record = {"C": str(c), "S": state, "L": str(t + 100), "P": str(pwm)}
            replies, inbox = inbox, []
            for text in sweep.step(record, replies):
                sent.append((c, text))
                r = answer(text)
                if r is None:
                    continue
                if r.get("OK") == "1":
                    if text == "LOOP,MANUAL":
                        state = "M"
                    elif text == "LOOP,AUTO":
                        state = "L"
                    elif text.startswith("EFC,"):
                        pwm = int(text[4:])
                inbox.append(r)
            pwm_log.append((state, pwm))
            c += 1
            if sweep.state in ("done", "failed"):
                break
        return sweep, sent, pwm_log

    def good(text):
        return {"CMD": text.split(",")[0], "OK": "1"}

    s, sent, log = run(parse_sweep("1000:3000:1000"), 10, 0, good, 200)
    texts = [t for _, t in sent]
    held = {p: sum(1 for st, q in log if st == "M" and q == p) for p in (1000, 2000, 3000)}
    checks["sequence"] = texts == ["LOOP,MANUAL", "EFC,1000", "EFC,2000", "EFC,3000", "LOOP,AUTO"] and s.state == "done"
    checks["dwell"] = all(10 <= n <= 12 for n in held.values())
    checks["parse"] = (parse_sweep("2000,12000") == [2000, 12000] and parse_sweep("62000:2000:-30000") == [62000, 32000, 2000]
                       and parse_sweep("hold") == [None])
    try:
        parse_sweep("0:70000:35000")
        checks["range"] = False
    except ValueError:
        checks["range"] = True

    s, sent, _ = run([1000], 10, 150, good, 200)  # L = t + 100: starts at t = 50
    checks["wait locked"] = sent[0] == (51, "LOOP,MANUAL")

    s, sent, log = run([None], 30, 0, good, 200)
    checks["hold"] = [t for _, t in sent] == ["LOOP,MANUAL", "LOOP,AUTO"] and sum(1 for st, _ in log if st == "M") >= 30

    s, sent, _ = run([1000, 2000], 10, 0, lambda t: {"CMD": "EFC", "ERR": "STATE"} if t.startswith("EFC") else good(t), 100)
    checks["error closes loop"] = s.state == "failed" and [t for _, t in sent][-1] == "LOOP,AUTO"

    s, sent, _ = run([1000], 10, 0, lambda t: None, 100)
    checks["retries"] = s.state == "failed" and [t for _, t in sent] == ["LOOP,MANUAL"] * 3 + ["LOOP,AUTO"]

    s, sent, _ = run([1000, 2000], 50, 0, good, 200, restart_at=20)
    checks["restart"] = s.state == "failed" and "LOOP,AUTO" not in [t for _, t in sent]

    s = Sweep([1000], 10, 0, log=lambda m: None)
    checks["abort"] = s.abort() == [] and s.step({"C": "1"}, []) == ["LOOP,MANUAL"] and s.abort() == ["LOOP,AUTO"]

    bad = [k for k, v in checks.items() if not v]
    print("selftest sweep", "OK" if not bad else "FAILED: %s" % bad)
    return 1 if bad else 0


def synthetic_logs(path):
    """Two runs with known properties, written as a logger CSV."""
    import math
    rows = []

    def row(uid, c, state, x, f, pwm, ks, tau=0):
        valid = ks == "V"
        rows.append({"uid": uid, "FW": "1.0-dev", "CK": "70", "C": c, "S": state, "X": "%.1f" % x, "F": "%.3f" % f,
                     "P": pwm, "T": tau, "KS": ks, "K": "10.000" if valid else "", "Z": 50000 if valid else "",
                     "KT": 20 if valid else "", "KE": 0, "RC": "P" if uid.endswith("1") else "W"})

    # Run 1: power-up, calibration, then the loop while the OCXO warms up:
    # offset 300 ppb decaying with 30 min, plus aging 1 ppb/day
    for c in range(1, 60001):
        f = 300 * math.exp(-c / 1800.0) + 0.5 + c / 86400.0
        if c <= 20:
            row("AAAA0001", c, "W", 0, 0, 32768, "N")
        elif c <= 500:
            row("AAAA0001", c, "C", 0, 0, 40000, "C" if c <= 200 else "W" if c <= 400 else "F")
        else:
            state = "A" if c <= 560 else "T" if c <= 1800 else "L"
            row("AAAA0001", c, state, 2.0 * math.sin(c / 7.0), f, 50000, "V", 300 if state == "L" else 60)
    # Run 2 (other unit): manual EFC at four PWM values, slope 10 ppt per step
    # at mid-range, curvature 0.2, zero offset at 50000; then 2 h free running
    # at 50001 with +0.2 ppb and a drift of +0.5 ppb/day, one log line lost
    k, nl, p0 = 0.01, 0.2, 50000

    def y(p):
        return k * ((p - p0) + nl / 65536.0 * ((p - 32768) ** 2 - (p0 - 32768) ** 2))

    c = 1000
    for pwm in (10000, 25000, 40000, 55000):
        for _ in range(300):
            row("AAAA0002", c, "M", 0, y(pwm), pwm, "V")
            c += 1
    for t in range(7200):
        if t == 100:  # a line lost on the serial link
            c += 1
            continue
        x = 0.2 * t + 0.5 / 86400 * t * t / 2
        row("AAAA0002", c, "M", x, 0.2 + 0.5 / 86400 * t, 50001, "V")
        c += 1
    with open(path, "w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=COLUMNS, extrasaction="ignore")
        w.writeheader()
        w.writerows(rows)


def selftest_evaluate() -> int:
    import io
    import math
    import os
    import re
    import tempfile

    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "log.csv")
        synthetic_logs(path)
        out = io.StringIO()
        evaluate([path], out)
    text = out.getvalue()

    def value(pattern):
        m = re.search(pattern, text)
        return float(m.group(1)) if m else math.nan

    def minutes(pattern):
        m = re.search(pattern, text)
        if not m:
            return math.nan
        parts = [int(v) for v in m.group(1).split(":")]
        return (parts[0] * 3600 + parts[1] * 60 + parts[2] if len(parts) == 3 else parts[0] * 60 + parts[1]) / 60

    checks = {
        # |300 exp(-t/1800) + (t - 59700 s)/1 day| (the final value includes the aging) falls
        # below 10 ppb at 100.2 min and below 1 ppb at 157.4 min; the 60 s mean lags by 0.5 min
        "10 ppb": abs(minutes(r"Within 10 ppb of it from ([\d:]+)") - 100.7) < 1,
        "1 ppb": abs(minutes(r"Within 1 ppb of it from ([\d:]+)") - 157.9) < 1,
        "trend": abs(value(r"trend while locked from 2 h after the warm-up: ([+-][\d.]+)") - 1.0) < 0.1,
        "states": "| 201 | 3:20 | calibration: warm-up gate |" in text and "First lock at C = 1801" in text,
        "reset cause": "Started by: power-on." in text and "Started by: WATCHDOG" in text,
        "K": abs(value(r"Straight line: K = ([+-][\d.]+)") - 10.0) < 0.5,
        "zero": abs(value(r"zero offset at PWM (\d+)") - 50000) < 800,
        "curvature": abs(value(r"changes by ([+-][\d.]+) %") - 20.0) < 0.5,
        "frequency": abs(value(r"Frequency ([+-][\d.]+) ppb at the start") - 0.2) < 0.002,
        "drift": abs(value(r"drift ([+-][\d.]+) ppb/day") - 0.5) < 0.01,
    }
    bad = [name for name, good in checks.items() if not good]
    print("selftest evaluate", "OK" if not bad else "FAILED: %s\n%s" % (bad, text))
    return 1 if bad else 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port", nargs="?")
    ap.add_argument("--baud", default="9600", metavar="RATE",
                    help='rate of the host port (default 9600), or "auto" to find it')
    ap.add_argument("--query", action="store_true", help="ask for the identification and settings at start")
    ap.add_argument("-o", "--output", default="-", help="CSV file (default: stdout)")
    ap.add_argument("--evaluate", nargs="+", metavar="CSV", help="evaluate logged CSV files")
    ap.add_argument("--cmd", metavar="COMMAND", help='send a command, e.g. "LOOP,MANUAL", and print the reply')
    ap.add_argument("--list-commands", action="store_true", help="list the commands for --cmd and the settings")
    ap.add_argument("--yes", action="store_true", help="confirm RECAL/RESET at once")
    ap.add_argument("--save-settings", metavar="FILE", help="write the unit's settings to FILE")
    ap.add_argument("--load-settings", metavar="FILE", help="set the unit's settings from FILE")
    ap.add_argument("--save-calibration", metavar="FILE", help="write the unit's calibration to FILE")
    ap.add_argument("--load-calibration", metavar="FILE", help="store the calibration of FILE in the unit")
    ap.add_argument("--send-file", metavar="FILE", help="send the NMEA/UBX messages of FILE to the receiver")
    ap.add_argument("--check-file", metavar="FILE", help="check FILE for --send-file and print what would be sent")
    ap.add_argument("--sweep", metavar="PWM", help='while logging: open the loop and set these PWM values, '
                    '"start:stop:step", "a,b,c" or "hold"; then close the loop and exit')
    ap.add_argument("--dwell", type=int, default=300, metavar="S", help="seconds per sweep value (default 300)")
    ap.add_argument("--wait-locked", type=int, default=7200, metavar="S",
                    help="start the sweep after this long locked (default 7200; 0: at once)")
    ap.add_argument("--characterise", action="store_true",
                    help="EFC sweep, free-running stretch and locked run in one go (see doc/characterisation.md)")
    ap.add_argument("--hold", type=int, default=86400, metavar="S",
                    help="--characterise: free-running stretch (default 86400; 0: none)")
    ap.add_argument("--run", type=int, default=86400, metavar="S",
                    help="--characterise: locked run at the end (default 86400; 0: none); --sweep none skips the sweep")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    if args.selftest:
        return selftest()
    if args.list_commands:
        print(command_list())
        return 0
    if args.cmd:
        try:
            check_command(args.cmd)
        except ValueError as e:
            print("--cmd %s: %s\n\n%s" % (args.cmd, e, command_list()), file=sys.stderr)
            return 2
    if args.evaluate:
        return evaluate(args.evaluate)
    receiver_messages = None
    for option, path in (("--check-file", args.check_file), ("--send-file", args.send_file)):
        if path:
            try:
                with open(path) as f:
                    receiver_messages = zqclock_receiver.parse_file(f.read())
            except (OSError, ValueError) as e:
                ap.error("%s %s: %s" % (option, path, e))
    if args.check_file:
        print(zqclock_receiver.describe(receiver_messages))
        return 0
    if not args.port:
        ap.error("port required")
    if args.baud != "auto":
        try:
            args.baud = int(args.baud)
        except ValueError:
            ap.error('--baud: a number or "auto"')
    plan, records, events = None, None, None
    if args.sweep or args.characterise:
        skip_sweep = args.characterise and args.sweep == "none"
        try:
            values = [] if skip_sweep else parse_sweep(args.sweep or "2000:62000:10000")
        except ValueError as e:
            ap.error("--sweep: %s" % e)
        if args.sweep == "none" and not args.characterise:
            ap.error('--sweep none only with --characterise')
        if args.dwell < 1 or args.wait_locked < 0 or args.hold < 0 or args.run < 0:
            ap.error("--dwell must be positive, --wait-locked, --hold and --run not negative")
        log = lambda s: print(s, file=sys.stderr)
        if args.characterise:
            if args.output == "-" or not args.output.endswith(".csv"):
                ap.error("--characterise needs -o <name>.csv (the other files are named after it)")
            base = args.output[:-4]
            events = open(base + "-events.txt", "a")

            def log(s):
                line = "%s %s" % (utc_now(), s)
                print(line, file=sys.stderr)
                events.write(line + "\n")
                events.flush()

            stages = [] if skip_sweep else [Sweep(values, args.dwell, args.wait_locked, log=log, name="EFC sweep")]
            if args.hold:
                stages.append(Sweep([None], args.hold, args.wait_locked, log=log, name="free running"))
            if args.run:
                stages.append(LogFor(args.run, log=log, name="locked run"))
            records = Records(base, log)
            log("characterisation started: sweep %s (%d s each), free running %d s, locked run %d s, "
                "each after %d s locked" % (args.sweep or "2000:62000:10000", args.dwell, args.hold, args.run,
                                             args.wait_locked))
        else:
            stages = [Sweep(values, args.dwell, args.wait_locked, log=log)]
        plan = Plan(stages, log=log)

    import serial  # pyserial

    class Port(LineLimit, serial.Serial):
        pass

    def open_port(timeout_s):
        port = Port(args.port, 9600 if args.baud == "auto" else args.baud, timeout=timeout_s)
        if args.baud == "auto":
            port.timeout = 0.5
            rate = find_baud(port)
            if rate is None:
                port.close()
                print("no zqclock unit answers at any rate (%s)" % ", ".join(map(str, BAUD_ORDER)), file=sys.stderr)
                sys.exit(1)
            print("host port at %d baud" % rate, file=sys.stderr)
            port.timeout = timeout_s
        return port

    if args.cmd:
        with open_port(0.5) as port:
            return run_command(port, args.cmd, args.yes)
    if args.send_file:
        with open_port(0.5) as port:
            return zqclock_receiver.send_messages(port, receiver_messages, log=lambda s: print(s, file=sys.stderr))
    if args.save_calibration:
        with open_port(0.5) as port:
            return save_calibration(port, args.save_calibration)
    if args.load_calibration:
        try:
            with open(args.load_calibration) as f:
                parse_settings(f.read())
        except (OSError, ValueError) as e:
            ap.error("--load-calibration: %s" % e)
        with open_port(0.5) as port:
            return load_calibration(port, args.load_calibration, log=lambda s: print(s, file=sys.stderr))
    if args.save_settings:
        with open_port(0.5) as port:
            return save_settings(port, args.save_settings)
    if args.load_settings:
        try:
            with open(args.load_settings) as f:
                # check the file before touching the unit
                for key, value in parse_settings(f.read()).items():
                    check_setting(key, value)
        except (OSError, ValueError) as e:
            ap.error("--load-settings: %s" % e)
        with open_port(0.5) as port:
            return load_settings(port, args.load_settings, log=lambda s: print(s, file=sys.stderr))

    out = sys.stdout if args.output == "-" else open(args.output, "a", newline="")
    writer = csv.DictWriter(out, fieldnames=COLUMNS, extrasaction="ignore")
    if args.output == "-" or out.tell() == 0:
        writer.writeheader()
    monitor = Monitor()
    with open_port(2) as port:
        if args.query or plan:
            port.write(id_query())
            port.write(settings_query())
            port.write(calibration_query())
        try:
            while True:
                raw = port.readline()
                if not raw:
                    continue
                record = monitor.feed(raw.decode("ascii", errors="replace"))
                if not record:
                    continue
                writer.writerow(record)
                out.flush()
                if records:
                    records.update(monitor)
                if plan:
                    replies, monitor.replies = monitor.replies, []
                    for text in plan.step(record, replies):
                        port.write(command(text))
                    if plan.state in ("done", "failed"):
                        break
                else:
                    monitor.replies = []
        except KeyboardInterrupt:
            if plan:
                for text in plan.abort():
                    print("interrupted: sending %s" % text, file=sys.stderr)
                    port.write(command(text))
                    port.flush()
            if events:
                events.write("%s interrupted\n" % utc_now())
            raise
    if records:
        records.update(monitor, final=True)
        out.close()
        with open(records.base + "-report.txt", "w") as f:
            evaluate([args.output], out=f)
        plan.log("characterisation %s; report in %s-report.txt" % (plan.state, records.base))
    return 0 if plan.state == "done" else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(0)
