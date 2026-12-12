#!/usr/bin/env python3
"""Log the status of a GPSDO running zqclock (ksjh/zqclock) to CSV.

The firmware sends standard NMEA 0183 TXT sentences with talker ZQ on its
host port, between the passed-through receiver sentences:

  90  ID=ksjh/zqclock;PROTO=1;FW=...;UID=...;CK=system clock MHz (start-up, every 60 s, on query)
  91  S=state;X=time error ns;F=frequency ppb;P=pwm;T=tau s;C=second counter (every second)
  92  N=sats used;Q=fix quality;L=s locked;H=s holdover;RF=reference G/P;V=sats in view;
      EL=EFC limit since the last lock -1/0/1                     (every second)
  93  O=outliers;R=resyncs;E=NMEA errors;M=missing PPS s;RC=cause of the last reset
      P power-on/W watchdog/S software/X reset pin/L low-power/U unknown (every 10 s)
  94  QS=qErr sign;QE=last qErr ps;QC=corrected;QA=pairing alarms
      (every 10 s, only with a u-blox receiver sending TIM-TP)
  95  SG/SR/SE/SC/SJ/SI=used/in view per constellation (every 10 s, only
      reported constellations)
  96  B=GPS baud in use;BS=0 configured/1 searching/2 other rate kept;
      HD=messages dropped towards the host;GO/HO=GPS/host RX overflows (every 10 s)
  97  KS=calibration V valid/N none/C,W,F stage while calibrating;K=EFC slope ppt per
      PWM step;Z=PWM for nominal frequency;KT=EFC settling time s;KE=last calibration
      error (every 10 s; K, Z and KT empty unless KS=V)

With a u-blox receiver the passthrough also carries binary UBX frames; a
status sentence directly behind one is found within the "line".

Status sentences are only used after the identification has been seen on the
port, so other devices using ZQ TXT sentences are not misinterpreted. With
--query the script asks for the identification ($CCZQQ,TXT) instead of
waiting for the periodic one.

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

Usage: zqclock_log.py /dev/ttyUSB0 [--baud 9600] [--query] [-o status.csv]
       zqclock_log.py --evaluate status.csv [more.csv ...]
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
COLUMNS = ["host_time_utc", "uid", "FW", "CK", "S", "X", "F", "P", "T", "C", "N", "Q", "L", "H", "RF", "V", "EL", "O", "R", "E", "M", "RC", "QS", "QE", "QC", "QA", "SG", "SR", "SE", "SC", "SJ", "SI", "B", "BS", "HD", "GO", "HO", "KS", "K", "Z", "KT", "KE"]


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
        self.ident = {}  # FW and CK from 90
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
                self.ident = {"FW": values.get("FW", ""), "CK": values.get("CK", "")}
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
        elif text_id in (93, 94, 95, 96, 97):
            self.diag.update(values)
        return None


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
    if errors:
        p("Calibration errors seen: %s (see the codes under Operation in doc/firmware.md)." % ", ".join(errors))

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
        "$ZQTXT,01,01,90,ID=ksjh/zqclock;PROTO=1;FW=1.0-dev;UID=3A7F21C4;CK=70*1F",
        "$ZQTXT,01,01,93,O=3;R=0;E=7;M=42;RC=P*02",
        "$ZQTXT,01,01,96,B=9600;BS=2;HD=5;GO=0;HO=1*38",
        "\ufffdb\r\x01\x10\x00$ZQTXT,01,01,94,QS=-1;QE=-10521;QC=3600;QA=0*42",  # behind a UBX frame
        "$ZQTXT,01,01,91,S=L;X=12.3;F=-1.234;P=50012;T=300;C=86400*00",
        "$ZQTXT,01,01,92,N=12;Q=1;L=3600;H=0;RF=P;V=23;EL=-1*7F",
    ]
    m = Monitor()
    records = [r for r in (m.feed(l) for l in lines) if r]
    ok = (len(records) == 1 and records[0]["S"] == "L" and records[0]["X"] == "12.3" and records[0]["C"] == "86400" and records[0]["F"] == "-1.234"
          and records[0]["N"] == "12" and records[0]["M"] == "42" and records[0]["QS"] == "-1" and records[0]["uid"] == "3A7F21C4"
          and records[0]["RC"] == "P" and records[0]["EL"] == "-1" and records[0]["B"] == "9600" and records[0]["HD"] == "5"
          and id_query() == b"$CCZQQ,TXT*%s\r\n" % checksum("CCZQQ,TXT").encode())
    print("selftest", "OK" if ok else "FAILED", records)
    return (0 if ok else 1) | selftest_evaluate()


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
    ap.add_argument("--baud", type=int, default=9600)
    ap.add_argument("--query", action="store_true", help="ask for the identification at start")
    ap.add_argument("-o", "--output", default="-", help="CSV file (default: stdout)")
    ap.add_argument("--evaluate", nargs="+", metavar="CSV", help="evaluate logged CSV files")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    if args.selftest:
        return selftest()
    if args.evaluate:
        return evaluate(args.evaluate)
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
