#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The backup of a headset's storage on the PC. It works on image files only so far; no headset is read or written.

  headset-backup.py take DIR --headset ID --store PROGRAM --unit N=FILE ...    a new backup in DIR
  headset-backup.py check DIR                                                  every file against the list
  headset-backup.py restore DIR 0/REGION --headset ID --store PROGRAM --unit 0=FILE [--check]
  headset-backup.py restore-table DIR --headset ID --store PROGRAM --unit 0=FILE

PROGRAM is installer/headset's oqvr-store, which describes the list and decides what may be put back. A backup is
complete when DIR has the file `list`; it is written last. DIR holds the headset's identity, certificates and
calibration: keep it, and give it to nobody.
"""
import argparse
import datetime
import hashlib
import os
import re
import shutil
import subprocess
import sys

BLOCK = 4096
NAME = re.compile(r"[A-Za-z0-9_-]{1,47}")
MADE = re.compile(r"made (\d{4}-\d\d-\d\d)")


class Refused(Exception):
    pass


def parse(text):
    """(headset, {unit: blocks}, [(unit, name, start, count, sha256 or None)]); every block of a unit once, or refused"""
    lines = text.split("\n")
    if lines[0] != "oqvr-backup 1" or lines[-2:] != ["end", ""] or not lines[1].startswith("headset "):
        raise Refused("the list is damaged or incomplete")
    units, regions, at = {}, [], {}
    for line in lines[3 if MADE.fullmatch(lines[2]) else 2:-2]:
        w = line.split(" ")
        if w[0] == "unit" and len(w) == 6 and int(w[1]) not in units:
            units[int(w[1])], at[int(w[1])] = int(w[3]), 0
        elif w[0] in ("region", "skip") and len(w) in (5, 6) and NAME.fullmatch(w[2]):
            unit, start, count = int(w[1]), int(w[3]), int(w[4])
            if at.get(unit) != start or count <= 0:
                raise Refused(f"the list has a hole or an overlap in unit {unit}, before {w[2]}")
            if w[0] == "skip" and not re.fullmatch(r"p\d\d-(userdata|oqvr_(sys1|sys2|state))", w[2]):
                raise Refused(f"the list leaves out {w[2]}")
            at[unit] = start + count
            if w[0] == "region":
                regions.append((unit, w[2], start, count, w[5] if len(w) == 6 else None))
        else:
            raise Refused(f"the list has a line of another kind: {line[:80]!r}")
    if 0 not in units or at != units:
        raise Refused("the list does not cover every unit to its end")
    if len({(u, n) for u, n, *_ in regions}) != len(regions):
        raise Refused("the list has a region twice")
    return lines[1][8:], units, regions


def dated(text, day=None):
    """The list with the day the backup was completed, today if not given; day "" takes it out."""
    lines = text.split("\n")
    lines[2:3 if MADE.fullmatch(lines[2]) else 2] = [] if day == "" else [f"made {day or datetime.date.today().isoformat()}"]
    return "\n".join(lines)


def made(text):
    """The day, or None: older backups have none."""
    m = MADE.fullmatch(text.split("\n")[2])
    return m and m[1]


def age(text):
    return f"Backup of {made(text) or 'date unknown'}."


def path_of(d, unit, name):
    return os.path.join(d, f"unit{unit}-{name}.img")


def store(a, cmd, *args, **kw):
    return subprocess.Popen([a.store, cmd, *(x for u in a.unit for x in ("--unit", u)), *args], **kw)


def take(a):
    if os.path.exists(a.dir):
        raise Refused(f"{a.dir} exists; a backup is never written over another")
    p = store(a, "list", "--headset", a.headset, stdout=subprocess.PIPE, text=True)
    text = p.communicate()[0]
    if p.returncode:
        raise Refused("the headset gave no list")
    _, units, regions = parse(text)
    need = sum(r[3] for r in regions) * BLOCK
    parent = os.path.dirname(os.path.abspath(a.dir))
    free = shutil.disk_usage(parent).free
    if free < need + (64 << 20):
        raise Refused(f"the backup needs {need >> 20} MiB, {parent} has {free >> 20} MiB")
    os.mkdir(a.dir, 0o700)
    sums = {}
    for unit, name, _, count, _ in regions:
        h, n = hashlib.sha256(), 0
        p = store(a, "read", f"{unit}/{name}", stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        with open(os.open(path_of(a.dir, unit, name), os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
            for b in iter(lambda: p.stdout.read(1 << 20), b""):
                h.update(b)
                f.write(b)
                n += len(b)
            f.flush()
            os.fsync(f.fileno())
        err = p.stderr.read().decode(errors="replace").strip()
        if p.wait() or n != count * BLOCK or err != f"sha256 {h.hexdigest()}":
            raise Refused(f"{unit}/{name} did not arrive whole: {n} of {count * BLOCK} bytes, {err[-200:]}")
        sums[unit, name] = h.hexdigest()
    out = []
    for line in text.split("\n"):
        w = line.split(" ")
        out.append(f"{line} {sums[int(w[1]), w[2]]}" if w[0] == "region" else line)
    check_files(a.dir, parse("\n".join(out))[2])        # from the disk, before the backup counts as one
    tmp = os.path.join(a.dir, "list.part")
    with open(os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w", newline="\n") as f:
        f.write(dated("\n".join(out)))
        f.flush()
        os.fsync(f.fileno())
    os.rename(tmp, os.path.join(a.dir, "list"))
    print(f"complete: {len(regions)} files, {need >> 20} MiB")


def check_file(d, unit, name, count, sha):
    path, h = path_of(d, unit, name), hashlib.sha256()
    if not os.path.isfile(path) or os.path.getsize(path) != count * BLOCK:
        raise Refused(f"{path} is missing or has another size")
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    if h.hexdigest() != sha:
        raise Refused(f"{path} is damaged")


def check_files(d, regions):
    for unit, name, _, count, sha in regions:
        check_file(d, unit, name, count, sha)


def list_text(d):
    path = os.path.join(d, "list")
    if not os.path.isfile(path):
        raise Refused(f"{d} is no complete backup: it has no list")
    with open(path, encoding="ascii", newline="") as f:
        return f.read()


def read_list(d):
    return parse(list_text(d))


def restore(a):
    who, _, regions = read_list(a.dir)
    if who != a.headset:
        raise Refused(f"this is the backup of another headset ({who}, not {a.headset})")
    args = ("--headset", a.headset, "--list", os.path.join(a.dir, "list"))
    if a.cmd == "restore-table":
        want = ("head", "tail")
    else:
        want = (a.region.removeprefix("0/"),)
        args += (*(["--check"] if a.check else []), a.region)
    found = [r for n in want for r in regions if r[0] == 0 and r[1] == n]
    if len(found) != len(want):
        raise Refused(f"the backup has no {' and '.join(want)} of unit 0")
    check_files(a.dir, found)
    print(age(list_text(a.dir)), flush=True)
    p = store(a, a.cmd, *args, stdin=subprocess.PIPE)
    try:
        with p.stdin:
            for unit, name, *_ in found:
                with open(path_of(a.dir, unit, name), "rb") as f:
                    shutil.copyfileobj(f, p.stdin, 1 << 20)
    except BrokenPipeError:
        pass                    # it refused, and said why
    return p.wait()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for cmd in ("take", "check", "restore", "restore-table"):
        p = sub.add_parser(cmd)
        p.add_argument("dir")
        if cmd == "restore":
            p.add_argument("region")
            p.add_argument("--check", action="store_true", help="everything but the writes")
        if cmd != "check":
            p.add_argument("--headset", required=True)
            p.add_argument("--store", required=True)
            p.add_argument("--unit", action="append", required=True)
    a = ap.parse_args()
    try:
        if a.cmd == "take":
            take(a)
        elif a.cmd == "check":
            who, _, regions = read_list(a.dir)
            check_files(a.dir, regions)
            print(f"complete: headset {who}, {len(regions)} files. {age(list_text(a.dir))}")
        else:
            return restore(a)
    except (Refused, OSError, ValueError) as e:
        print(f"headset-backup: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
