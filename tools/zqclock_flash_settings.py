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

--extract-calibration writes the calibration of one record as a file in
the format of `zqclock_log.py --save-calibration`; store it in a unit
with `zqclock_log.py <port> --load-calibration <file>`. The record in use
is taken unless --seq names another one; a record without a valid
calibration or with a CRC error is refused. A flash record has no unit ID
and no time, so the file names the dump, page, slot and sequence instead.

--image writes a flash image of 64 KB: the firmware binary, 0xFF up to
the settings pages, then one record with the calibration (and the
settings of a `zqclock_log.py --save-settings` file, or the defaults), the
second page erased. Flashing it replaces whatever settings the unit has:

    st-flash write zqclock-board-a.bin 0x8000000

The normal firmware binary keeps the stored settings; use the image only
to give a unit a known calibration (e.g. after changing the Bluepill).
The values are checked as the firmware checks a CAL or SET command.

Usage: zqclock_flash_settings.py settings.bin
       zqclock_flash_settings.py --brief settings.bin   (one line per valid record)
       zqclock_flash_settings.py --extract-calibration settings.bin [--seq N] -o board-a.cal
       zqclock_flash_settings.py --image zqclock.bin --calibration board-a.cal
                                 [--settings unit.txt] -o zqclock-board-a.bin
       zqclock_flash_settings.py --selftest

A dump is the two pages (2048 bytes), or a full 64 KB dump of the flash,
of which the last 2 KB are used. Keys and units are those of the status
sentences 97 and 99 (src/core/status_nmea.h).
"""

import argparse
import os
import re
import struct
import sys
import zlib

MAGIC = 0x4F445347  # "GSDO" little endian
VERSION = 7  # 6 has the same layout, with the PPS offset in ns
PAGE_SIZE = 1024
SETTINGS_OFFSET = 0xF800  # first settings page, from the start of the flash (0x0800F800)
FLASH_SIZE = 0x10000
HEADER = 16
CALIB_FORMAT = 1  # KF: the calibration format of record versions 6 and 7 (src/core/calibration.h)
# settings_t as laid out by the firmware (little endian, natural alignment):
# k_ppt_e3 i32, pwm0 u16, cal_settle_s u16, cal_valid u8, utc_offset_h i8,
# date_format u8, contrast u8, pps_offset i32, gps_baud u32, tau_max_s u16,
# status_output u8, qerr_mode u8, ref_mode u8, gnss_tx u8, pps_format u8, pad
PAYLOAD = struct.Struct("<iHHBbBBiIHBBBBBx")
RECORD = (HEADER + PAYLOAD.size + 4 + 3) & ~3  # 48
FIELDS = ("k_ppt_e3", "pwm0", "cal_settle_s", "cal_valid", "utc_offset_h", "date_format",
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


def fmt_k(k_ppt_e3):
    sign = "-" if k_ppt_e3 < 0 else ""
    a = abs(k_ppt_e3)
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
        "  K  = %s ppt per PWM step (EFC slope)" % fmt_k(rec["k_ppt_e3"]),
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
        page, slot, rec["sequence"], rec["version"], fmt_k(rec["k_ppt_e3"]), rec["pwm0"],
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


# ---------------------------------------------------------------- calibration files and images
# Values as the firmware accepts them: CAL (host_cmd.c, calib_plausible) and SET (settings_set)

CAL_KEYS = ("KF", "K", "Z", "KT")
SETTING_KEYS = ("UO", "DF", "CT", "PO", "PF", "TM", "GB", "SO", "QM", "RM", "GT")
K_MAX_PPT_E3 = 1000000
SETTLE_VALUES = (20, 40, 80, 160)  # the settling times the fine stage passes through
TAU_VALUES = (60, 120, 300, 600, 1200, 2400, 3600)
BAUD_VALUES = (9600, 19200, 38400, 57600, 115200, 230400, 460800)
PF_CODES = {"100": 0, "IRIGH": 1, "10": 2, "200": 3, "500": 4}
PO_MAX_PS = 99999900


def defaults():
    """settings_defaults: no calibration."""
    return dict(k_ppt_e3=0, pwm0=32768, cal_settle_s=0, cal_valid=0, utc_offset_h=0, date_format=4,
                contrast=80, pps_offset=0, gps_baud=9600, tau_max_s=300, status_output=1,
                qerr_mode=0, ref_mode=0, gnss_tx=0, pps_format=0)


def parse_file(text, allowed, what):
    """{key: value} of a KEY=VALUE file (# lines are comments), keys among `allowed`."""
    out = {}
    for n, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        key, sep, value = line.partition("=")
        key, value = key.strip(), value.strip()
        if not sep:
            raise ValueError("%s, line %d: %r is not KEY=VALUE" % (what, n, line))
        if key not in allowed:
            raise ValueError("%s, line %d: unknown key %s (expected %s)" % (what, n, key, ", ".join(allowed)))
        if key in out:
            raise ValueError("%s, line %d: %s given twice" % (what, n, key))
        out[key] = value
    return out


def text_int(t, lo, hi):
    """Decimal integer with optional sign, as text_int in settings.c; None if not."""
    if not re.fullmatch(r"[+-]?[0-9]{1,7}", t):
        return None
    v = int(t)
    return v if lo <= v <= hi else None


def parse_milli(t):
    """Up to 6 digits, optionally a point and 1-3 decimals, as parse_milli in host_cmd.c: value * 1000."""
    m = re.fullmatch(r"([+-]?)([0-9]{1,6})(?:\.([0-9]{1,3}))?", t)
    if not m:
        return None
    v = int(m.group(2)) * 1000 + int((m.group(3) or "").ljust(3, "0"))
    return -v if m.group(1) == "-" else v


def apply_calibration(rec, cal):
    """Sets the calibration fields of `rec` from a calibration file's {key: value}."""
    missing = [k for k in CAL_KEYS if k not in cal]
    if missing:
        raise ValueError("calibration file without %s" % ", ".join(missing))
    if text_int(cal["KF"], 0, 65535) != CALIB_FORMAT:
        raise ValueError("calibration format KF=%s; this tool writes format %d" % (cal["KF"], CALIB_FORMAT))
    k = parse_milli(cal["K"])
    if k is None or k == 0 or abs(k) > K_MAX_PPT_E3:
        raise ValueError("K=%s is not a plausible EFC slope" % cal["K"])
    z = text_int(cal["Z"], 0, 65535)
    if z is None:
        raise ValueError("Z=%s is not a PWM value (0..65535)" % cal["Z"])
    kt = text_int(cal["KT"], 0, 65535)
    if kt not in SETTLE_VALUES:
        raise ValueError("KT=%s is not a settling time the calibration uses (%s)"
                         % (cal["KT"], ", ".join(map(str, SETTLE_VALUES))))
    rec.update(k_ppt_e3=k, pwm0=z, cal_settle_s=kt, cal_valid=1)


# What each user setting is and which values the firmware takes (SET over the host
# port, the keys of sentence 99); zqclock_log.py --list-commands prints it
SETTING_HELP = {
    "UO": ("UTC offset, h", "-14 to 14"),
    "DF": ("date format", " ".join(DATE_NAMES)),
    "CT": ("contrast, %", "0 to 100"),
    "PO": ("PPS offset, ns", "-99999.9 to 99999.9, at most one decimal"),
    "PF": ("PPS output", "10 100 200 500 (ms pulse) or IRIGH"),
    "TM": ("Tau max, s", " ".join(map(str, TAU_VALUES))),
    "GB": ("GPS baud rate", " ".join(map(str, BAUD_VALUES))),
    "SO": ("status output", "1 0"),
    "QM": ("qErr correction", "AUTO OFF"),
    "RM": ("reference", "GNSS PPS"),
    "GT": ("own commands to the receiver", "AUTO LISTEN"),
}


def check_setting(key, value):
    """Raises ValueError unless the firmware accepts SET,<key>,<value>."""
    if key not in SETTING_KEYS:
        raise ValueError("unknown setting %s (known: %s)" % (key, " ".join(SETTING_KEYS)))
    apply_setting(defaults(), key, value)


def apply_setting(rec, key, value):
    """Sets one user setting from its sentence-99 text, as settings_set; raises ValueError."""
    bad = ValueError("%s=%s is not a value the firmware accepts" % (key, value))
    if key == "UO":
        v = text_int(value, -14, 14)
        if v is None: raise bad
        rec["utc_offset_h"] = v
    elif key == "DF":
        if value not in DATE_NAMES: raise bad
        rec["date_format"] = DATE_NAMES.index(value)
    elif key == "CT":
        v = text_int(value, 0, 100)
        if v is None: raise bad
        rec["contrast"] = v
    elif key == "PO":
        m = re.fullmatch(r"([+-]?)([0-9]{1,7})(?:\.([0-9]))?", value)
        if not m: raise bad
        ps = int(m.group(2)) * 1000 + int(m.group(3) or 0) * 100
        ps = -ps if m.group(1) == "-" else ps
        if int(m.group(2)) > 99999: raise bad
        if abs(ps) > PO_MAX_PS: raise bad
        rec["pps_offset"] = ps
    elif key == "PF":
        if value not in PF_CODES: raise bad
        rec["pps_format"] = PF_CODES[value]
    elif key == "TM":
        v = text_int(value, 0, 9999)
        if v not in TAU_VALUES: raise bad
        rec["tau_max_s"] = v
    elif key == "GB":
        v = text_int(value, 0, 999999)
        if v not in BAUD_VALUES: raise bad
        rec["gps_baud"] = v
    elif key in ("SO", "QM", "RM", "GT"):
        names = {"SO": ("0", "1"), "QM": ("AUTO", "OFF"), "RM": ("GNSS", "PPS"), "GT": ("AUTO", "LISTEN")}[key]
        if value not in names: raise bad
        field = {"SO": "status_output", "QM": "qerr_mode", "RM": "ref_mode", "GT": "gnss_tx"}[key]
        rec[field] = names.index(value)


def calibration_text(rec, source):
    """A calibration file for one record, readable by zqclock_log.py --load-calibration."""
    lines = ["# zqclock calibration (tools/zqclock_flash_settings.py --extract-calibration)",
             "# from %s; a flash record has no unit ID and no time" % source,
             "# The calibration belongs to the board (OCXO and EFC circuit): label the file with the board.",
             "# restore with: tools/zqclock_log.py <port> --load-calibration <this file>",
             "# KF=format, K=EFC slope ppt per PWM step, Z=PWM for nominal frequency,",
             "# KT=EFC settling time s (as in status sentence 97, doc/firmware.md)",
             "KF=%d" % CALIB_FORMAT, "K=%s" % fmt_k(rec["k_ppt_e3"]), "Z=%d" % rec["pwm0"],
             "KT=%d" % rec["cal_settle_s"]]
    return "\n".join(lines) + "\n"


def extract_calibration(data, seq=None, name="the dump"):
    """(text of the calibration file, (page, slot, sequence)) for the record in use or sequence `seq`."""
    entries = scan(data)
    if seq is None:
        chosen = in_use(entries)
        if chosen is None:
            raise ValueError("no valid record in %s" % name)
    else:
        found = [e for e in entries if e[2] == "valid" and e[3]["sequence"] == seq]
        if not found:
            raise ValueError("no valid record with sequence %d in %s" % (seq, name))
        chosen = found[0]
    page, slot, _, rec = chosen
    if not rec["cal_valid"]:
        raise ValueError("record sequence %d holds no valid calibration" % rec["sequence"])
    where = "%s, page %d, slot %d, sequence %d" % (name, page, slot, rec["sequence"])
    return calibration_text(rec, where), (page, slot, rec["sequence"])


def check_firmware(fw):
    """Raises ValueError unless `fw` looks like an STM32F103 firmware that leaves the settings pages free."""
    if len(fw) < 8:
        raise ValueError("the firmware file is too short")
    if len(fw) > SETTINGS_OFFSET:
        raise ValueError("the firmware is %d bytes and would overlap the settings pages at 0x%X"
                         % (len(fw), SETTINGS_OFFSET))
    sp, reset = struct.unpack_from("<II", fw, 0)
    if not (0x20000000 < sp <= 0x20005000 and 0x08000000 <= reset < 0x08000000 + SETTINGS_OFFSET):
        raise ValueError("not a firmware binary for 0x08000000 (stack 0x%08X, reset 0x%08X); "
                         "use the .bin, not the .elf or .hex" % (sp, reset))


def make_image(fw, cal, settings=None):
    """The 64 KB flash image: firmware, 0xFF, one record (sequence 1), second page erased."""
    check_firmware(fw)
    rec = defaults()
    apply_calibration(rec, cal)
    for key, value in (settings or {}).items():
        apply_setting(rec, key, value)
    image = bytearray(fw) + b"\xff" * (FLASH_SIZE - len(fw))
    image[SETTINGS_OFFSET:SETTINGS_OFFSET + RECORD] = encode(rec, 1)
    return bytes(image)


def selftest():
    base = dict(k_ppt_e3=10123, pwm0=34889, cal_settle_s=12, cal_valid=1, utc_offset_h=1, date_format=3,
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

    # Calibration file from the record in use (seq 2), and from an older one
    text, where = extract_calibration(bytes(pages), name="test.bin")
    cal = parse_file(text, CAL_KEYS, "test")
    checks["extract in use"] = where == (0, 1, 2) and cal == {"KF": "1", "K": "10.123", "Z": "34889", "KT": "12"}
    checks["extract has no unit line"] = not re.search(r"^# unit ", text, re.M)
    checks["extract by sequence"] = parse_file(extract_calibration(bytes(pages), 1)[0], CAL_KEYS, "t")["Z"] == "65535"
    try:
        extract_calibration(bytes(pages), 3)  # the record with the CRC error
        checks["extract refuses a CRC error"] = False
    except ValueError:
        checks["extract refuses a CRC error"] = True
    nocal = bytearray(b"\xff" * 2048)
    nocal[0:48] = encode(defaults(), 1)
    try:
        extract_calibration(bytes(nocal))
        checks["extract refuses no calibration"] = False
    except ValueError:
        checks["extract refuses no calibration"] = True

    # Image: fake firmware, the calibration above (KT 12 is not one the firmware passes through)
    fw = struct.pack("<II", 0x20005000, 0x08000101) + bytes(range(256)) * 10
    cal = {"KF": "1", "K": "-25.661", "Z": "34898", "KT": "20"}
    img = make_image(fw, cal, {"PO": "-0.5", "PF": "IRIGH", "TM": "600", "GB": "460800", "DF": "dd.mm.yy",
                               "UO": "+1", "RM": "PPS", "GT": "LISTEN", "QM": "OFF", "SO": "0", "CT": "70"})
    got = report(img, short=True)
    checks["image size and firmware"] = len(img) == 65536 and img[:len(fw)] == fw and \
        img[len(fw):SETTINGS_OFFSET] == b"\xff" * (SETTINGS_OFFSET - len(fw))
    checks["image record"] = got == ["page=0 slot=0 seq=1 ver=7 K=-25.661 Z=34898 KT=20 cal=1 UO=1 DF=3 CT=70 "
                                     "PO=-0.5 PF=1 TM=600 GB=460800 SO=0 QM=1 RM=1 GT=1 in_use"]
    checks["image second page erased"] = img[SETTINGS_OFFSET + PAGE_SIZE:] == b"\xff" * PAGE_SIZE
    checks["image defaults"] = report(make_image(fw, cal), short=True)[0].endswith(
        "UO=0 DF=4 CT=80 PO=0.0 PF=0 TM=300 GB=9600 SO=1 QM=0 RM=0 GT=0 in_use")
    refused = {
        "K=0": (fw, dict(cal, K="0"), None), "K too large": (fw, dict(cal, K="1000.001"), None),
        "KT 30": (fw, dict(cal, KT="30"), None), "KF 2": (fw, dict(cal, KF="2"), None),
        "Z 65536": (fw, dict(cal, Z="65536"), None), "TM 500": (fw, cal, {"TM": "500"}),
        "GB 4800": (fw, cal, {"GB": "4800"}), "PO 2 decimals": (fw, cal, {"PO": "1.25"}),
        "UO 15": (fw, cal, {"UO": "15"}), "firmware too large": (fw + b"\0" * SETTINGS_OFFSET, cal, None),
        "not a .bin": (b"\x7fELF" + fw, cal, None),
    }
    checks["help for every key"] = sorted(SETTING_HELP) == sorted(SETTING_KEYS)
    for key, value, ok in (("TM", "600", True), ("TM", "500", False), ("XX", "1", False), ("PO", "-0.5", True),
                           ("DF", "yy-mm-dd", True), ("GT", "listen", False)):
        try:
            check_setting(key, value)
            checks["check %s=%s" % (key, value)] = ok
        except ValueError:
            checks["check %s=%s" % (key, value)] = not ok
    for what, args in refused.items():
        try:
            make_image(*args)
            checks["refuses " + what] = False
        except ValueError:
            checks["refuses " + what] = True
    bad = [k for k, v in checks.items() if not v]
    print("selftest flash settings", "OK" if not bad else "FAILED: %s" % bad)
    return 1 if bad else 0


def main(argv):
    if len(argv) == 2 and argv[1] == "--selftest":
        return selftest()
    ap = argparse.ArgumentParser(description="zqclock settings pages: list, extract a calibration, build an image",
                                 epilog="See the module docstring for details.")
    ap.add_argument("dump", nargs="?", help="flash dump: the two settings pages or the whole 64 KB flash")
    ap.add_argument("--brief", action="store_true", help="one line per valid record")
    ap.add_argument("--extract-calibration", action="store_true",
                    help="write the calibration of a record of DUMP as a calibration file (-o)")
    ap.add_argument("--seq", type=int, help="record by sequence number (default: the record in use)")
    ap.add_argument("--image", metavar="FIRMWARE", help="firmware .bin to combine with a calibration (-o)")
    ap.add_argument("--calibration", metavar="FILE", help="calibration file for --image")
    ap.add_argument("--settings", metavar="FILE", help="settings file for --image (default: the defaults)")
    ap.add_argument("-o", dest="out", metavar="FILE", help="output file")
    a = ap.parse_args(argv[1:])
    try:
        if a.image:
            if not a.calibration or not a.out or a.dump or a.extract_calibration:
                ap.error("--image needs --calibration and -o, and no dump")
            with open(a.image, "rb") as f:
                fw = f.read()
            with open(a.calibration) as f:
                cal = parse_file(f.read(), CAL_KEYS, a.calibration)
            settings = None
            if a.settings:
                with open(a.settings) as f:
                    settings = parse_file(f.read(), SETTING_KEYS, a.settings)
            image = make_image(fw, cal, settings)
            with open(a.out, "wb") as f:
                f.write(image)
            print("wrote %s: %s (%d bytes) and the calibration K=%s Z=%s KT=%s%s; flashing it replaces "
                  "the unit's settings" % (a.out, os.path.basename(a.image), len(fw), cal["K"], cal["Z"], cal["KT"],
                                           " with the settings of " + a.settings if a.settings
                                           else " with the default settings"))
            return 0
        if not a.dump:
            ap.error("a dump file is needed")
        with open(a.dump, "rb") as f:
            data = f.read()
        if a.extract_calibration:
            if not a.out:
                ap.error("--extract-calibration needs -o")
            text, (page, slot, seq) = extract_calibration(data, a.seq, os.path.basename(a.dump))
            with open(a.out, "w") as f:
                f.write(text)
            print("wrote %s: calibration of page %d, slot %d, sequence %d" % (a.out, page, slot, seq))
            return 0
        print("\n".join(report(data, a.brief)))
    except (ValueError, OSError) as e:
        print(e, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
