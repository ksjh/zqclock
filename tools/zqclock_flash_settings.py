#!/usr/bin/env python3
"""Lists the settings records in a flash dump of a zqclock unit.

The firmware keeps its settings and calibration as CRC-protected records
in the last two flash pages (src/core/settings.h): each save appends a
48-byte record, the valid record with the highest sequence number is the
one in use, and when a page is full the other page is erased. Reading
these pages shows every record still there, so one can check what was
saved when, without the host port.

Reading the pages with an ST-Link (changes nothing in flash; the MCU may
be reset when the programmer connects):

    st-flash read settings.bin 0x0800F800 2048

Usage: zqclock_flash_settings.py settings.bin
       zqclock_flash_settings.py --brief settings.bin   (one line per valid record)
       zqclock_flash_settings.py --selftest

The file is the two pages (2048 bytes), or a full 64 KB dump of the
flash, of which the last 2 KB are used. Keys and units are those of the
status sentences 97 and 99 (src/core/status_nmea.h).
"""

import struct
import sys
import zlib

MAGIC = 0x4F445347  # "GSDO" little endian
VERSION = 7  # 6 has the same layout, with the PPS offset in ns
PAGE_SIZE = 1024
HEADER = 16
# settings_t as laid out by the firmware (little endian, natural alignment):
# k_e15 i32, pwm0 u16, cal_settle_s u16, cal_valid u8, utc_offset_h i8,
# date_format u8, contrast u8, pps_offset i32, gps_baud u32, tau_max_s u16,
# status_output u8, qerr_mode u8, ref_mode u8, gnss_tx u8, pps_format u8, pad
PAYLOAD = struct.Struct("<iHHBbBBiIHBBBBBx")
RECORD = (HEADER + PAYLOAD.size + 4 + 3) & ~3  # 48
FIELDS = ("k_e15", "pwm0", "cal_settle_s", "cal_valid", "utc_offset_h", "date_format",
          "contrast", "pps_offset", "gps_baud", "tau_max_s", "status_output", "qerr_mode",
          "ref_mode", "gnss_tx", "pps_format")

DATE_NAMES = ("dd/mm/yy", "mm/dd/yy", "yy/mm/dd", "dd.mm.yy", "yy-mm-dd", "yyyymmdd")
PPS_NAMES = {0: "100", 1: "IRIGH", 2: "10", 3: "200", 4: "500"}


def decode_slot(raw):
    """Returns (status, record dict or None) for one 48-byte slot."""
    if raw == b"\xff" * RECORD:
        return "erased", None
    magic, seq, version, length, _ = struct.unpack_from("<IIHHI", raw, 0)
    if magic != MAGIC:
        return "no zqclock record (interrupted write, or another firmware's data)", None
    if length != PAYLOAD.size:
        return "unknown length %d (version %d)" % (length, version), None
    if version not in (6, VERSION):
        return "unknown version %d" % version, None
    crc_at = HEADER + PAYLOAD.size
    if struct.unpack_from("<I", raw, crc_at)[0] != zlib.crc32(raw[:crc_at]):
        return "CRC error (interrupted write)", None
    rec = dict(zip(FIELDS, PAYLOAD.unpack_from(raw, HEADER)))
    rec["sequence"] = seq
    rec["version"] = version
    # PPS offset in ps; version 6 stored ns (the firmware converts the same way)
    rec["pps_offset_ps"] = rec["pps_offset"] * 1000 if version == 6 else rec["pps_offset"]
    return "valid", rec


def scan(data):
    """Returns a list of (page, slot, status, record) for both pages."""
    if len(data) == 65536:
        data = data[-2 * PAGE_SIZE:]
    if len(data) != 2 * PAGE_SIZE:
        raise ValueError("expected 2048 bytes (the two settings pages) or a 64 KB dump, got %d" % len(data))
    out = []
    for page in range(2):
        base = page * PAGE_SIZE
        for slot in range(PAGE_SIZE // RECORD):
            raw = data[base + slot * RECORD:base + (slot + 1) * RECORD]
            status, rec = decode_slot(raw)
            out.append((page, slot, status, rec))
    return out


def newer(a, b):
    """Wrap-safe "sequence a is newer than b", as in settings_load."""
    d = (a - b) & 0xFFFFFFFF
    return d != 0 and d < 0x80000000


def in_use(entries):
    """The record the firmware loads: as settings_load, the valid record with the
    highest sequence number (wrap-safe), scanning each page up to its first erased slot."""
    best = None
    for page in range(2):
        for p, slot, status, rec in entries:
            if p != page:
                continue
            if status == "erased":
                break
            if status != "valid":
                continue
            if best is None or newer(rec["sequence"], best[3]["sequence"]):
                best = (p, slot, status, rec)
    return best


def fmt_k(k_e15):
    sign = "-" if k_e15 < 0 else ""
    a = abs(k_e15)
    return "%s%d.%03d" % (sign, a // 1000, a % 1000)


def fmt_po(ps):
    sign = "-" if ps < 0 else ""
    a = abs(ps) // 100  # 0.1 ns steps
    return "%s%d.%d" % (sign, a // 10, a % 10)


def describe(rec):
    """Human-readable lines for one record, with the keys of sentences 97 and 99."""
    cal = "valid" if rec["cal_valid"] else "none (the values below are not used)"
    lines = [
        "calibration: %s" % cal,
        "  K  = %s ppt per PWM step (EFC slope)" % fmt_k(rec["k_e15"]),
        "  Z  = %d (PWM for nominal frequency)" % rec["pwm0"],
        "  KT = %d s (EFC settling time)" % rec["cal_settle_s"],
        "settings:",
        "  UO = %+d h (UTC offset)" % rec["utc_offset_h"],
        "  DF = %s (date format)" % (DATE_NAMES[rec["date_format"]] if rec["date_format"] < 6
                                     else "invalid %d" % rec["date_format"]),
        "  CT = %d %% (contrast)" % rec["contrast"],
        "  PO = %s ns (PPS offset, positive: later)" % fmt_po(rec["pps_offset_ps"]),
        "  PF = %s (PPS output)" % PPS_NAMES.get(rec["pps_format"], "invalid %d" % rec["pps_format"]),
        "  TM = %d s (Tau max)" % rec["tau_max_s"],
        "  GB = %d (GPS baud rate)" % rec["gps_baud"],
        "  SO = %d (status output)" % rec["status_output"],
        "  QM = %s (qErr)" % ("AUTO" if rec["qerr_mode"] == 0 else "OFF"),
        "  RM = %s (reference)" % ("GNSS" if rec["ref_mode"] == 0 else "PPS"),
        "  GT = %s (GPS TX)" % ("AUTO" if rec["gnss_tx"] == 0 else "LISTEN"),
    ]
    return lines


def brief(rec, page, slot):
    """One line per valid record, for comparisons (the host test uses it)."""
    return ("page=%d slot=%d seq=%d ver=%d K=%s Z=%d KT=%d cal=%d UO=%d DF=%d CT=%d PO=%s PF=%d "
            "TM=%d GB=%d SO=%d QM=%d RM=%d GT=%d") % (
        page, slot, rec["sequence"], rec["version"], fmt_k(rec["k_e15"]), rec["pwm0"],
        rec["cal_settle_s"], rec["cal_valid"], rec["utc_offset_h"], rec["date_format"],
        rec["contrast"], fmt_po(rec["pps_offset_ps"]), rec["pps_format"], rec["tau_max_s"],
        rec["gps_baud"], rec["status_output"], rec["qerr_mode"], rec["ref_mode"], rec["gnss_tx"])


def changes(entries):
    """For each valid record (by page and slot), the fields that differ from the
    record with the next lower sequence number, as (key, old, new)."""
    valid = [(p, slot, rec) for p, slot, status, rec in entries if status == "valid"]
    out = {}
    for p, slot, rec in valid:
        prev = None
        for q, slot2, other in valid:
            if newer(rec["sequence"], other["sequence"]) and (
                    prev is None or newer(other["sequence"], prev["sequence"])):
                prev = other
        if prev is None:
            continue
        def value(line):
            # "  Z  = 34889 (PWM ...)" -> ("Z", "34889"); "calibration: valid" -> ("calibration", "valid")
            sep = "=" if "=" in line else ":"
            key, val = line.split(sep, 1)
            return key.strip(), val.split(" (")[0].strip()
        old, new = describe(prev), describe(rec)
        out[(p, slot)] = (prev["sequence"], [(value(b)[0], value(a)[1], value(b)[1])
                                             for a, b in zip(old, new) if a != b])
    return out


def report(data, short=False):
    entries = scan(data)
    used = in_use(entries)
    diffs = changes(entries)
    out = []
    if short:
        for page, slot, status, rec in entries:
            if status == "valid":
                out.append(brief(rec, page, slot) + (" in_use" if used and used[:2] == (page, slot) else ""))
        return out
    for page in range(2):
        out.append("Page %d (0x%08X):" % (page, 0x0800F800 + page * PAGE_SIZE))
        erased_from = None
        for p, slot, status, rec in entries:
            if p != page:
                continue
            if status == "erased":
                if erased_from is None:
                    erased_from = slot
                continue
            if erased_from is not None:
                out.append("  slots %d..%d erased" % (erased_from, slot - 1))
                erased_from = None
            if status != "valid":
                out.append("  slot %2d: %s" % (slot, status))
                continue
            mark = "   <- in use" if used and used[:2] == (p, slot) else ""
            out.append("  slot %2d: sequence %d, version %d%s" % (slot, rec["sequence"], rec["version"], mark))
            if (p, slot) in diffs:
                prev_seq, d = diffs[(p, slot)]
                what = ", ".join("%s %s -> %s" % c for c in d) if d else "nothing (saved again unchanged)"
                out.append("    changed since sequence %d: %s" % (prev_seq, what))
            out.extend("    " + line for line in describe(rec))
        if erased_from is not None:
            out.append("  slots %d..%d erased" % (erased_from, PAGE_SIZE // RECORD - 1))
    if used is None:
        out.append("No valid record: the firmware starts with the defaults.")
    else:
        out.append("In use: page %d, slot %d, sequence %d." % (used[0], used[1], used[3]["sequence"]))
    return out


def encode(rec, seq, version=VERSION):
    """Builds a record as settings_encode does (for the self-test)."""
    payload = PAYLOAD.pack(*[rec[f] for f in FIELDS])
    body = struct.pack("<IIHHI", MAGIC, seq, version, PAYLOAD.size, 0) + payload
    raw = body + struct.pack("<I", zlib.crc32(body))
    return raw + b"\xff" * (RECORD - len(raw))


def selftest():
    base = dict(k_e15=10123, pwm0=34889, cal_settle_s=12, cal_valid=1, utc_offset_h=1, date_format=3,
                contrast=80, pps_offset=-452600, gps_baud=9600, tau_max_s=300, status_output=1,
                qerr_mode=0, ref_mode=0, gnss_tx=0, pps_format=0)
    pages = bytearray(b"\xff" * 2048)
    pages[0:48] = encode(dict(base, pwm0=65535), 1)
    pages[48:96] = encode(base, 2)
    bad = bytearray(encode(base, 3))
    bad[20] ^= 1  # corrupted payload: CRC error
    pages[96:144] = bad
    pages[1024:1072] = encode(dict(base, pps_offset=-452), 0, version=6)  # older record, offset in ns
    lines = report(bytes(pages), short=True)
    checks = {
        "two pages scanned": len(lines) == 3,
        "in use is seq 2": lines[1].endswith("in_use") and "seq=2 " in lines[1],
        "65535 kept": "Z=65535" in lines[0],
        "version 6 ns converted": "PO=-452.0 " in lines[2] and "ver=6" in lines[2],
        "K format": "K=10.123" in lines[1],
        "PO 0.1 ns": "PO=-452.6" in lines[1],
    }
    text = report(bytes(pages))
    checks["CRC error listed"] = any("CRC error" in l for l in text)
    checks["erased range"] = any("slots 3..20 erased" in l for l in text)
    full = b"\x00" * (65536 - 2048) + bytes(pages)
    checks["64 KB dump"] = report(full, short=True) == lines
    bad = [k for k, v in checks.items() if not v]
    print("selftest flash settings", "OK" if not bad else "FAILED: %s" % bad)
    return 1 if bad else 0


def main(argv):
    if len(argv) == 2 and argv[1] == "--selftest":
        return selftest()
    short = "--brief" in argv
    files = [a for a in argv[1:] if a != "--brief"]
    if len(files) != 1:
        print(__doc__, file=sys.stderr)
        return 2
    with open(files[0], "rb") as f:
        data = f.read()
    try:
        print("\n".join(report(data, short)))
    except ValueError as e:
        print(e, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
