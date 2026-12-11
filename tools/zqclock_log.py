#!/usr/bin/env python3
"""Log the status of a GPSDO running zqclock (ksjh/zqclock) to CSV.

The firmware sends standard NMEA 0183 TXT sentences with talker ZQ on its
host port, between the passed-through receiver sentences:

  90  ID=ksjh/zqclock;PROTO=1;FW=...;UID=...;CK=system clock MHz (start-up, every 60 s, on query)
  91  S=state;X=time error ns;F=frequency ppb;P=pwm;T=tau s;C=second counter (every second)
  92  N=sats used;Q=fix quality;L=s locked;H=s holdover;RF=reference G/P;V=sats in view;
      EL=EFC limit since the last lock -1/0/1                     (every second)
  93  O=outliers;R=resyncs;E=NMEA errors;M=missing PPS s          (every 10 s)
  94  QS=qErr sign;QE=last qErr ps;QC=corrected;QA=pairing alarms
      (every 10 s, only with a u-blox receiver sending TIM-TP)
  95  SG/SR/SE/SC/SJ/SI=used/in view per constellation (every 10 s, only
      reported constellations)
  96  B=GPS baud in use;BS=0 configured/1 searching/2 other rate kept;
      HD=messages dropped towards the host;GO/HO=GPS/host RX overflows (every 10 s)

With a u-blox receiver the passthrough also carries binary UBX frames; a
status sentence directly behind one is found within the "line".

Status sentences are only used after the identification has been seen on the
port, so other devices using ZQ TXT sentences are not misinterpreted. With
--query the script asks for the identification ($CCZQQ,TXT) instead of
waiting for the periodic one.

Usage: zqclock_log.py /dev/ttyUSB0 [--baud 9600] [--query] [-o status.csv]
       zqclock_log.py --selftest
Requires pyserial for logging (not for --selftest).
"""

import argparse
import csv
import datetime
import sys
from functools import reduce

SIGNATURE = "ksjh/zqclock"
SUPPORTED_PROTO = 1
COLUMNS = ["host_time_utc", "uid", "S", "X", "F", "P", "T", "C", "N", "Q", "L", "H", "RF", "V", "EL", "O", "R", "E", "M", "QS", "QE", "QC", "QA", "SG", "SR", "SE", "SC", "SJ", "SI", "B", "BS", "HD", "GO", "HO"]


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


class Monitor:
    """Turns lines from the port into one record per second."""

    def __init__(self):
        self.identified = False
        self.uid = ""
        self.current = None  # record being assembled from 91 and 92
        self.diag = {}  # latest 93 and 94 values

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
            return None
        if not self.identified:
            return None  # could be another ZQ device
        if text_id == 91:
            self.current = dict(values)
        elif text_id == 92 and self.current is not None:
            record = {"host_time_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="milliseconds"),
                      "uid": self.uid}
            record.update(self.current)
            record.update(values)
            record.update(self.diag)
            self.current = None
            return record
        elif text_id in (93, 94, 95, 96):
            self.diag.update(values)
        return None


def selftest() -> int:
    # Sentences as produced by the firmware (see test/test_status.c)
    lines = [
        "$ZQTXT,01,01,91,S=L;X=12.3;F=-1.234;P=50012;T=300;C=86400*00",  # before identification: ignored
        "$ZQTXT,01,01,90,ID=other/device;PROTO=1*00",  # wrong checksum and foreign: ignored
        "$GPGGA,092750.000,5321.6802,N,00630.3372,W,1,8,1.03,61.7,M,55.2,M,,*76",
        "$ZQTXT,01,01,90,ID=ksjh/zqclock;PROTO=1;FW=1.0-dev;UID=3A7F21C4;CK=70*1F",
        "$ZQTXT,01,01,93,O=3;R=0;E=7;M=42*45",
        "$ZQTXT,01,01,96,B=9600;BS=2;HD=5;GO=0;HO=1*38",
        "\ufffdb\r\x01\x10\x00$ZQTXT,01,01,94,QS=-1;QE=-10521;QC=3600;QA=0*42",  # behind a UBX frame
        "$ZQTXT,01,01,91,S=L;X=12.3;F=-1.234;P=50012;T=300;C=86400*00",
        "$ZQTXT,01,01,92,N=12;Q=1;L=3600;H=0;RF=P;V=23;EL=-1*7F",
    ]
    m = Monitor()
    records = [r for r in (m.feed(l) for l in lines) if r]
    ok = (len(records) == 1 and records[0]["S"] == "L" and records[0]["X"] == "12.3" and records[0]["C"] == "86400" and records[0]["F"] == "-1.234"
          and records[0]["N"] == "12" and records[0]["M"] == "42" and records[0]["QS"] == "-1" and records[0]["uid"] == "3A7F21C4"
          and records[0]["EL"] == "-1" and records[0]["B"] == "9600" and records[0]["HD"] == "5"
          and id_query() == b"$CCZQQ,TXT*%s\r\n" % checksum("CCZQQ,TXT").encode())
    print("selftest", "OK" if ok else "FAILED", records)
    return 0 if ok else 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port", nargs="?")
    ap.add_argument("--baud", type=int, default=9600)
    ap.add_argument("--query", action="store_true", help="ask for the identification at start")
    ap.add_argument("-o", "--output", default="-", help="CSV file (default: stdout)")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    if args.selftest:
        return selftest()
    if not args.port:
        ap.error("port required")

    import serial  # pyserial

    out = sys.stdout if args.output == "-" else open(args.output, "a", newline="")
    writer = csv.DictWriter(out, fieldnames=COLUMNS, extrasaction="ignore")
    if args.output == "-" or out.tell() == 0:
        writer.writeheader()
    monitor = Monitor()
    with serial.Serial(args.port, args.baud, timeout=2) as port:
        if args.query:
            port.write(id_query())
        while True:
            raw = port.readline()
            if not raw:
                continue
            record = monitor.feed(raw.decode("ascii", errors="replace"))
            if record:
                writer.writerow(record)
                out.flush()


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(0)
