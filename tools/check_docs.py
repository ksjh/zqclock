#!/usr/bin/env python3
"""Check that the documentation still matches the firmware.

Nothing here names a documentation file: the files are found with
`git ls-files`, and the facts come from the code, by running programs
of the host test build and the logger:

  doc_facts               status sentence keys per text id, system clock
  ui_preview --menu-items menu item labels
  ui_preview --screen-names status screen names
  tools/zqclock_log.py --list-commands  the keys of SET

Checks:
  1. Every $ZQTXT example sentence in a Markdown file has a valid checksum,
     a known text id and only keys the firmware writes for that id;
     $ZQCMD commands and $ttZQQ queries have a valid checksum.
  2. Every description of a status sentence names exactly the firmware's
     keys: Markdown table rows "| 9x | ... |" and comment/docstring blocks
     that start with the text id ("91  S=...", " *   92  every second: ...").
  3. Every Python list named COLUMNS that holds status keys holds all keys
     of the sentences other than 90 (identification) and 98 (command
     replies).
  4. Every repository path mentioned in a text file exists: Markdown links,
     backticked paths in Markdown, and paths starting with src/, doc/,
     tools/, test/, lib/, cmake/ (or core/, hw/, app/ below src/) anywhere.
     Paths in other repositories are written owner/repo:path and skipped.
  5. Every menu label appears in backticks in at least one Markdown file.
  6. Some Markdown file lists all status screen names in turning order,
     each in backticks, separated by ", " (the one list of screen names).
  7. tools/zqclock_log.py --list-commands lists exactly the keys of
     sentence 99 under SET.
  8. tools/zqclock_states.py --check: the state graph matches the code
     (constants, enums, status letters, functions) and its generated
     files are up to date.

Usage: tools/check_docs.py [build-test directory, default build-test]
Exit status 0 if everything matches, 1 otherwise (problems are listed).
"""

import os
import re
import subprocess
import sys
from functools import reduce

ROOT = subprocess.run(["git", "rev-parse", "--show-toplevel"], capture_output=True, text=True, check=True).stdout.strip()
TEXT_EXT = (".md", ".c", ".h", ".py", ".txt", ".yml", ".ld", ".cmake")

problems = []


def problem(where, what):
    problems.append(f"{where}: {what}")


def tracked_files():
    out = subprocess.run(["git", "ls-files"], cwd=ROOT, capture_output=True, text=True, check=True).stdout
    return [f for f in out.splitlines() if f.endswith(TEXT_EXT) or os.path.basename(f) == "CMakeLists.txt"]


def read(path):
    with open(os.path.join(ROOT, path), encoding="utf-8", errors="replace") as fh:
        return fh.read()


def facts(build):
    keys, clock = {}, None
    out = subprocess.run([os.path.join(build, "doc_facts")], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        f = line.split()
        if f[0] == "clock":
            clock = int(f[1])
        elif f[0] == "keys":
            keys[int(f[1])] = set(f[2:])
    menu = subprocess.run([os.path.join(build, "ui_preview"), "--menu-items"], capture_output=True, text=True,
                          check=True).stdout.splitlines()
    screens = subprocess.run([os.path.join(build, "ui_preview"), "--screen-names"], capture_output=True, text=True,
                             check=True).stdout.splitlines()
    return keys, clock, menu, screens


# "KEY=" and "K1/K2/K3=" (several keys sharing one description)
KEY_RE = re.compile(r"(?<![A-Za-z0-9_])([A-Z]{1,5}(?:/[A-Z]{1,5})*)=")


def keys_in(text):
    found = set()
    for m in KEY_RE.finditer(text):
        found.update(m.group(1).split("/"))
    return found


def checksum(body):
    return "%02X" % reduce(lambda acc, ch: acc ^ ord(ch), body, 0)


def check_sentences(path, text, keys):
    for m in re.finditer(r"\$((?:ZQCMD|[A-Z]{2}ZQQ),[^\s`*]*)\*([0-9A-Fa-f]{2})", text):
        body, given = m.group(1), m.group(2).upper()
        if checksum(body) != given:
            line = text.count("\n", 0, m.start()) + 1
            problem(f"{path}:{line}", f"checksum of ${body} is {checksum(body)}, not {given}")
    for m in re.finditer(r"\$(ZQTXT,[^\s`*]*)\*([0-9A-Fa-f]{2})", text):
        body, given = m.group(1), m.group(2).upper()
        line = text.count("\n", 0, m.start()) + 1
        if checksum(body) != given:
            problem(f"{path}:{line}", f"checksum of ${body} is {checksum(body)}, not {given}")
        fields = body.split(",", 4)
        if len(fields) != 5 or not fields[3].isdigit() or int(fields[3]) not in keys:
            problem(f"{path}:{line}", f"unknown text id in ${body}")
            continue
        extra = keys_in(fields[4].replace(";", " ;")) - keys[int(fields[3])]
        if extra:
            problem(f"{path}:{line}", f"sentence {fields[3]} has keys the firmware does not write: {sorted(extra)}")


def compare(where, tid, found, keys):
    missing, extra = keys[tid] - found, found - keys[tid]
    if missing:
        problem(where, f"sentence {tid} described without {sorted(missing)}")
    if extra:
        problem(where, f"sentence {tid} described with keys the firmware does not write: {sorted(extra)}")


def check_descriptions(path, text, keys):
    lines = text.splitlines()
    ids = "|".join(str(i) for i in keys)
    row = re.compile(r"^\|\s*(%s)\s*\|" % ids)
    start = re.compile(r"^\s*(?:\*|#)?\s*(%s)\s{2,}\S" % ids)
    i = 0
    while i < len(lines):
        m = row.match(lines[i])
        if m and path.endswith(".md"):
            compare(f"{path}:{i + 1}", int(m.group(1)), keys_in(lines[i]), keys)
            i += 1
            continue
        m = start.match(lines[i])
        if m and not path.endswith(".md"):
            tid, block, j = int(m.group(1)), lines[i], i + 1
            indent = len(lines[i]) - len(lines[i].lstrip(" *#"))
            # continuation: deeper indented lines that are not the next id
            while j < len(lines) and not start.match(lines[j]) and lines[j].strip(" *#") \
                    and len(lines[j]) - len(lines[j].lstrip(" *#")) > indent:
                block += " " + lines[j]
                j += 1
            if keys_in(block):  # a block that lists keys at all
                compare(f"{path}:{i + 1}", tid, keys_in(block), keys)
            i = j
            continue
        i += 1


def check_columns(path, text, keys):
    for m in re.finditer(r"COLUMNS\s*=\s*\[([^\]]*)\]", text):
        cols = set(re.findall(r"\"([^\"]+)\"", m.group(1)))
        status = set().union(*(keys[i] for i in keys if i not in (88, 90, 98)))
        if not cols & status:
            continue  # some other COLUMNS list
        missing = status - cols
        if missing:
            line = text.count("\n", 0, m.start()) + 1
            problem(f"{path}:{line}", f"COLUMNS lacks status keys {sorted(missing)}")


GENERATED = re.compile(r"^(build[^/]*/|zqclock[^/]*\.(bin|elf|map)$)")


def path_exists(p, base_dirs):
    p = p.rstrip("/.,:;)")
    if not p or GENERATED.match(p):
        return True
    return any(os.path.exists(os.path.join(ROOT, b, p)) for b in base_dirs)


def check_paths(path, text):
    here = os.path.dirname(path)
    bases = ["", here]
    candidates = []
    if path.endswith(".md"):
        for m in re.finditer(r"\]\(([^)#\s]+)(?:#[^)]*)?\)", text):  # [text](link)
            if not re.match(r"[a-z]+:", m.group(1)):
                candidates.append((m.start(), m.group(1)))
        for m in re.finditer(r"`([\w./-]*\.(?:md|c|h|py|ld|txt|yml|s|cfg|json|jpg|png))`", text):  # `file`
            candidates.append((m.start(), m.group(1)))
    # (a path after "owner/repo:" is in another repository and not checked)
    for m in re.finditer(r"(?<![\w./:-])((?:src|doc|tools|test|lib|cmake)/[\w./-]*[\w/])", text):
        candidates.append((m.start(), m.group(1)))
    for m in re.finditer(r"(?<![\w./:-])((?:core|hw|app)/\w+\.[ch])\b", text):
        candidates.append((m.start(), "src/" + m.group(1)))
    seen = set()
    for pos, p in candidates:
        if p in seen or p.startswith("/") or "<" in p or "*" in p:
            continue
        seen.add(p)
        if not path_exists(p, bases):
            problem(f"{path}:{text.count(chr(10), 0, pos) + 1}", f"path {p} does not exist")


def main():
    build = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build-test"))
    keys, clock, menu, screens = facts(build)
    files = tracked_files()
    markdown = ""
    for f in files:
        if f == "tools/check_docs.py":
            continue  # describes the patterns, does not use them
        text = read(f)
        if f.endswith(".md"):
            markdown += text
            check_sentences(f, text, keys)
        check_descriptions(f, text, keys)
        if f.endswith(".py"):
            check_columns(f, text, keys)
        check_paths(f, text)
    for label in menu:
        if f"`{label}`" not in markdown:
            problem("menu", f"label `{label}` does not appear in backticks in any Markdown file")
    listed = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "zqclock_log.py"), "--list-commands"],
                            capture_output=True, text=True, check=True).stdout
    set_keys = set(re.findall(r"^    ([A-Z]{2}) ", listed, re.M))
    if set_keys != keys[99]:
        problem("tools/zqclock_log.py --list-commands", f"SET keys {sorted(set_keys)}, sentence 99 has {sorted(keys[99])}")
    states = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "zqclock_states.py"), "--check"],
                            capture_output=True, text=True)
    if states.returncode != 0:
        for line in states.stdout.splitlines():
            if line.startswith("  "):
                problem("tools/zqclock_states.py --check", line.strip())
    screen_list = ", ".join(f"`{name}`" for name in screens)
    if screen_list not in " ".join(markdown.split()):
        problem("screens", f"no Markdown file lists the screen names in order: {screen_list}")
    print(f"check_docs: {len(files)} files, status keys of {sorted(keys)}, {len(menu)} menu labels, "
          f"{len(screens)} screen names, clock {clock} MHz")
    for p in problems:
        print("  " + p)
    print("check_docs:", "OK" if not problems else f"{len(problems)} problem(s)")
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
