#!/usr/bin/env python3
"""State graph of the firmware: check doc/states.json and render it.

doc/states.json describes the firmware's states and transitions (operating
mode, PLL, calibration, receiver baud rate) for readers and for tests; see
doc/states.md for its format. It is written by hand, so this tool keeps
it in step with the code:

  tools/zqclock_states.py           check, then write doc/states.md and the
                                    SVGs states-<machine>.svg in doc (needs Graphviz)
  tools/zqclock_states.py --check   check only, and that the generated files
                                    are up to date (run by tools/check_docs.py)

Checks:
  1. Structure: unique ids, every from/to a state of its machine ('self'
     and '*' allowed), every constant named in a transition defined.
  2. Constants: the 'code' text of each constant appears in its 'file'
     (whitespace-insensitive), so a changed default fails here.
  3. Enums: every member of a machine's C enum is mapped by a state, and
     every mapped name exists; the status letters derived from the code
     (e.g. "ATLH"[pll_state]) match the states' 'observe'; the KE codes
     match calib_error_t; the anchor texts of the other keys appear.
  4. Sources: every function named in a transition's 'source' is defined
     in the file named before it.
  5. Generated files: doc/states.md is what this tool writes now, and each SVG
     states-<machine>.svg in doc carries the hash of the current JSON.
"""

import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "doc" / "states.json"
MD = ROOT / "doc" / "states.md"

problems = []


def problem(where, what):
    problems.append(f"{where}: {what}")


def froms(t):
    return t["from"] if isinstance(t["from"], list) else [t["from"]]


def norm(text):
    return " ".join(text.split())


def code_text(path):
    return (ROOT / path).read_text(encoding="utf-8")


def c_enum_members(text, type_name):
    """Members of 'typedef enum {...} type_name;' or, for a name starting
    'anonymous enum starting X', of the first 'enum {' whose first member
    starts with X."""
    if type_name.startswith("anonymous enum starting "):
        prefix = type_name.split()[-1]
        m = re.search(r"enum\s*\{\s*(" + prefix + r"\w*[^}]*)\}", text)
    else:
        m = re.search(r"typedef enum\s*\{([^}]*)\}\s*" + re.escape(type_name) + r"\s*;", text)
    if not m:
        return None
    body = re.sub(r"//[^\n]*", "", m.group(1))
    return [x.split("=")[0].strip() for x in body.split(",") if x.strip()]


# ------------------------------------------------------------------ checks

def check_structure(d):
    consts = set(d["constants"])
    machines = {m["id"]: m for m in d["machines"]}
    for m in d["machines"]:
        sids = [s["id"] for s in m["states"]]
        if len(sids) != len(set(sids)):
            problem(m["id"], "duplicate state id")
        if m["initial"] not in sids:
            problem(m["id"], f"initial state {m['initial']} unknown")
        tids = [t["id"] for t in m["transitions"]]
        if len(tids) != len(set(tids)):
            problem(m["id"], "duplicate transition id")
        for t in m["transitions"]:
            for f in froms(t):
                if f != "*" and f not in sids:
                    problem(t["id"], f"from {f} unknown")
            if t["to"] not in sids and t["to"] != "self":
                problem(t["id"], f"to {t['to']} unknown")
            for name in re.findall(r"\b(?:PLL|CAL|BAUD|HSE|GPS|FIX|SAMPLE|PWM0|RESET|HOST|MANUAL)_[A-Z0-9_]+\b",
                                   json.dumps(t)):
                if name not in consts:
                    problem(t["id"], f"constant {name} unknown")
        for s in m["states"]:
            if s.get("submachine") and s["submachine"] not in machines:
                problem(f"{m['id']}.{s['id']}", f"submachine {s['submachine']} unknown")
        if m.get("parent"):
            pm, _, ps = m["parent"].partition(".")
            if pm not in machines or ps not in [s["id"] for s in machines[pm]["states"]]:
                problem(m["id"], f"parent {m['parent']} unknown")


def check_constants(d):
    for name, c in d["constants"].items():
        if norm(c["code"]) not in norm(code_text(c["file"])):
            problem(f"constant {name}", f"'{c['code']}' not found in {c['file']} (value changed?)")


def letters_from_code(file, key):
    """The letter string indexed by an enum in the code, e.g. "ATLH"."""
    m = re.search(r'"([A-Z]+)"\[' + key + r"\(", code_text(file))
    return m.group(1) if m else None


def check_mapping(m, enum_spec, field):
    members = c_enum_members(code_text(enum_spec["file"]), enum_spec["type"])
    if members is None:
        problem(m["id"], f"enum {enum_spec['type']} not found in {enum_spec['file']}")
        return None
    mapped = {s.get(field) for s in m["states"] if s.get(field)}
    for name in mapped - set(members):
        problem(m["id"], f"{field} {name} is not a member of {enum_spec['type']}")
    for name in set(members) - mapped:
        problem(m["id"], f"{enum_spec['type']} member {name} has no state (new state in the code?)")
    return members


def check_letters(m, enum_spec, field, members, accessor):
    letters = letters_from_code("src/app/main.c", accessor)
    if letters is None:
        problem(m["id"], f"letter string for {accessor} not found in src/app/main.c")
        return
    if enum_spec.get("letters") != letters:
        problem(m["id"], f"letters {enum_spec.get('letters')} in the JSON, {letters} in the code")
    key = enum_spec["letters_key"]
    for s in m["states"]:
        if not s.get(field) or s.get("final"):
            continue
        want = letters[members.index(s[field])]
        have = s.get("observe", {}).get(key)
        if have != want:
            problem(f"{m['id']}.{s['id']}", f"observe {key} is {have!r}, the code shows {want!r}")


def check_enums(d):
    for m in d["machines"]:
        if "c_enum" in m:
            members = check_mapping(m, m["c_enum"], "c")
            if members and m["c_enum"].get("letters"):
                check_letters(m, m["c_enum"], "c", members, "pll_state")
        if "stage_enum" in m:
            members = check_mapping(m, m["stage_enum"], "stage")
            if members:
                check_letters(m, m["stage_enum"], "stage", members, "calib_stage")
    for key, e in d["enums"].items():
        for anchor in e.get("code", []):
            if norm(anchor) not in norm(code_text(e["file"])):
                problem(f"enum {key}", f"'{anchor}' not found in {e['file']}")
        if "c_enum" in e:
            members = c_enum_members(code_text(e["file"]), e["c_enum"])
            names = [n.split("_", 2)[-1] for n in members or []]
            want = {str(i): n for i, n in enumerate(names)}
            have = {k: v.upper() for k, v in e["values"].items()}
            if have != want:
                problem(f"enum {key}", f"values {have} in the JSON, {want} from {e['c_enum']}")
    # the letters the status description lists
    doc = code_text("src/core/status_nmea.h")
    for letter in d["enums"]["91.S"]["values"]:
        if not re.search(r"\b" + letter + r" [a-z]", doc):
            problem("enum 91.S", f"state {letter} not described in src/core/status_nmea.h")


PATH_RE = re.compile(r"(?:src|tools|test)/[\w/.-]+\.(?:c|h|py)")


def check_sources(d):
    for m in d["machines"]:
        for t in m["transitions"]:
            src = t.get("source")
            if not src:
                continue
            current = None
            for part in re.split(r",\s*", src):
                part = re.sub(r"\([^)]*\)", "", part)
                for tok in part.split():
                    if PATH_RE.fullmatch(tok):
                        current = tok
                        if not (ROOT / tok).is_file():
                            problem(t["id"], f"source file {tok} missing")
                            current = None
                    elif current and re.fullmatch(r"[a-z_][a-z0-9_]*", tok):
                        if not re.search(r"^\w[\w\s*]*\b" + tok + r"\(", code_text(current), re.M):
                            problem(t["id"], f"function {tok} not defined in {current}")


# ------------------------------------------------------------------ rendering

ANY = "ANY"


def edges(m):
    """(from, to, transition); a transition from every state comes from ANY."""
    sids = [s["id"] for s in m["states"]]
    for t in m["transitions"]:
        fs = froms(t)
        if (fs == ["*"] or set(fs) == set(sids)) and t["to"] != "self":
            yield ANY, t["to"], t
            continue
        for f in (sids if fs == ["*"] else fs):
            yield f, (f if t["to"] == "self" else t["to"]), t


def observe_label(s):
    parts = []
    for k in ("91.S", "97.KS", "96.BS"):
        v = s.get("observe", {}).get(k)
        if v is not None:
            parts.append(f"{k.split('.')[1]}=" + ("/".join(map(str, v)) if isinstance(v, list) else str(v)))
    return ", ".join(parts)


def json_hash(raw):
    return hashlib.sha256(raw).hexdigest()[:16]


def to_dot(d, m, digest):
    q = lambda s: s.replace('"', '\\"')
    out = ["digraph states {",
           f'  graph [rankdir=LR, fontname="Helvetica", fontsize=12, nodesep=0.35, ranksep=0.6, labelloc=t, '
           f'label="{q(m["title"])}", comment="doc/states.json sha256={digest}"];',
           '  node [shape=box, style="rounded,filled", fillcolor="#ffffff", fontname="Helvetica", fontsize=10];',
           '  edge [fontname="Helvetica", fontsize=8, color="#555555"];',
           '  __init [shape=point, width=0.12, label=""];']
    for s in m["states"]:
        obs = observe_label(s)
        lab = s["label"] + (f"\\n{obs}" if obs else "")
        extra = ""
        if s.get("transient"):
            extra = ', style="rounded,dashed,filled"'
        if s.get("final"):
            extra = ", peripheries=2"
        if s.get("submachine"):
            lab += f"\\n[{s['submachine']}]"
            extra += ', fillcolor="#fffbe0"'
        out.append(f'  {s["id"]} [label="{q(lab)}"{extra}];')
    out.append(f"  __init -> {m['initial']};")
    pairs = {}
    for f, t, tr in edges(m):
        pairs.setdefault((f, t), []).append(tr)
    if any(f == ANY for f, _ in pairs):
        out.append(f'  {ANY} [label="any state", shape=plaintext, style="", fontcolor="#555555"];')
    for (f, t), trs in pairs.items():
        kinds = {tr["trigger"]["kind"] for tr in trs}
        style = " style=dashed" if kinds & {"command", "button"} else ""
        colour = ' color="#b03030"' if "hw" in kinds else ""
        lab = "\\n".join(sorted({tr["id"].split(".", 1)[1] for tr in trs}))
        out.append(f'  {f} -> {t} [label="{q(lab)}"{style}{colour}];')
    out.append("}")
    return "\n".join(out) + "\n"


def cell(s):
    return s.replace("|", "\\|").replace("$ZQCMD,", "")


def to_markdown(d):
    out = ["# Firmware states and transitions", "",
           "Generated by `tools/zqclock_states.py` from `doc/states.json`; edit the JSON and run the tool, "
           "not this file. The JSON is the machine-readable form (for tests: each transition has an id, a "
           "trigger, a guard, the expected observations and a stimulus); `tools/check_docs.py` checks it "
           "against the code.", "",
           "Legend: solid arrows: samples, time or internal events; dashed: host command, menu or button; "
           "red: hardware (clock, watchdog, power). Arrow labels are transition ids without the machine "
           "prefix. S, KS and BS are keys of the status sentences 91, 97 and 96.", "",
           "Format of the JSON: `machines` holds `app` (operating mode), `pll` (inside RUNNING), "
           "`calibration` (inside CALIBRATING) and `baud` (receiver baud rate, in parallel). A state's "
           "`observe` says how it shows (status keys such as `91.S`, the lock outputs PA0/PA1, the display); "
           "`c` and `stage` name the C enum member it corresponds to. A transition has `from` (a state, a "
           "list or `*`), `to` (a state or `self`), a `trigger` (`kind`: sample, time, window, data, command, "
           "button, hw, internal), and optionally `guard`, `actions`, `timing`, `stimulus` (how a test setup "
           "can provoke it), `notes` and `source` (file and function). `constants` holds the defaults the "
           "guards refer to, each with the code line it comes from. Guards use x (time error of the sample), "
           "dx (change against the last accepted sample) and xf (|x| filtered over about 16 s), see "
           "`conventions`.", ""]
    for m in d["machines"]:
        out += [f"## {m['title']}", "", f"![{m['title']}](states-{m['id']}.svg)", "",
                "| Transition | From | To | Trigger | Guard |", "|---|---|---|---|---|"]
        for t in m["transitions"]:
            tr = t["trigger"]
            trig = tr.get("command") or tr.get("event", "")
            if tr.get("menu"):
                trig += f" (menu {tr['menu']})"
            out.append(f"| `{t['id']}` | {', '.join(froms(t))} | {t['to']} | {cell(trig)} | {cell(t.get('guard', ''))} |")
        out.append("")
    return "\n".join(out)


def render(d, raw, outdir):
    digest = json_hash(raw)
    files = {outdir / "states.md": to_markdown(d)}
    dots = {outdir / f"states-{m['id']}.svg": to_dot(d, m, digest) for m in d["machines"]}
    return files, dots, digest


def main():
    check_only = "--check" in sys.argv[1:]
    raw = SRC.read_bytes()
    d = json.loads(raw)
    check_structure(d)
    check_constants(d)
    check_enums(d)
    check_sources(d)
    files, dots, digest = render(d, raw, SRC.parent)
    if check_only:
        for path, text in files.items():
            if not path.is_file() or path.read_text(encoding="utf-8") != text:
                problem(path.relative_to(ROOT), "out of date: run tools/zqclock_states.py")
        for path in dots:
            if not path.is_file() or f"doc/states.json sha256={digest}" not in path.read_text(encoding="utf-8"):
                problem(path.relative_to(ROOT), "out of date: run tools/zqclock_states.py (needs Graphviz)")
    elif not problems:
        for path, text in files.items():
            path.write_text(text, encoding="utf-8")
        if not shutil.which("dot"):
            problem("render", "Graphviz (dot) not installed: SVGs not written")
        else:
            with tempfile.TemporaryDirectory() as tmp:
                for path, text in dots.items():
                    dot = Path(tmp) / (path.stem + ".dot")
                    dot.write_text(text, encoding="utf-8")
                    subprocess.run(["dot", "-Tsvg", str(dot), "-o", str(path)], check=True)
    n_t = sum(len(m["transitions"]) for m in d["machines"])
    n_s = sum(len(m["states"]) for m in d["machines"])
    print(f"zqclock_states: {len(d['machines'])} machines, {n_s} states, {n_t} transitions, "
          f"{len(d['constants'])} constants")
    for p in problems:
        print("  " + p)
    print("zqclock_states:", "OK" if not problems else f"{len(problems)} problem(s)")
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
