#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""kernels.py LOADERS KERNELS [--all]: which loader of a build starts on each of a set of kernels, without a headset.

    LOADERS  loader/build.sh's output (loaders.json, GROUP/*.ko)
    KERNELS  a directory with, at any depth, one folder per kernel:
               linux-version.txt       its /proc/version line
               module_layout_crc.txt   the CRC of its module_layout export
               vmlinux.btf             its BTF (optional, but nothing is accepted without it)
               kallsyms.txt            its symbols, "address type name" by address (optional, likewise)
               crcs.txt                the CRCs of all its exports, "0xcrc name" (optional)
    --all    every loader on every kernel, not only those the launch would try

Follows the launch (apk/launch.sh): the loaders whose group matches the release, or every one, newest first, with a
warning, when none does; then the kernel's own checks of the module (symbol versions, exports) and the self-check
(check.c runs selfcheck.c itself) of the loader and of ion_secmap. The verdict of a kernel:

    fits        a loader and its helpers are accepted
    warns       accepted, but the release is new to the map, or a listed release stands in for something unverified
    refuses     no loader is accepted: each reason has the measured and the expected value
    incomplete  a loader's module_layout matches, but the kernel's BTF or symbols are missing here

Exit 0 when every kernel fits or warns. Not covered: the module's relocations, what the loader reads of the headset
itself, and the jump.
"""
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
MODULES = ("quest_kexec", "ion_secmap", "marker_read")
ENODEV = 19


def pairs(text):
    """{symbol: crc} of "0xcrc symbol" lines."""
    return {f[1]: int(f[0], 16) for f in map(str.split, text.splitlines()) if len(f) == 2}


def run(*cmd):
    return subprocess.run([str(c) for c in cmd], capture_output=True, text=True)


def module(ko):
    versions = run("modprobe", "--dump-modversions", ko)
    tables = run(sys.executable, "-I", HERE / "tables.py", ko)
    crcs = pairs(versions.stdout)
    if "module_layout" not in crcs:
        sys.exit(f"{ko}: no symbol versions: {versions.stderr.strip()}")
    return {"crcs": crcs, "tables": tables.stdout if tables.returncode == 0 else ""}


class Kernel:
    def __init__(self, d):
        self.dir = d
        self.release = re.match(r"Linux version (\S+)", (d / "linux-version.txt").read_text())[1]
        self.layout = int((d / "module_layout_crc.txt").read_text(), 16)
        crcs = d / "crcs.txt"
        self.crcs = pairs(crcs.read_text()) if crcs.exists() else {}
        self.btf, self.map = d / "vmlinux.btf", d / "kallsyms.txt"
        self.missing = [p.name for p in (self.btf, self.map) if not p.exists()]
        self.exports = set()
        if self.map.exists():
            self.exports = set(re.findall(r" __ksymtab_(\S+)$", self.map.read_text(), re.M))

    def loads(self, mod):
        """The kernel's own reasons to refuse the module."""
        known = {**self.crcs, "module_layout": self.layout}
        bad = [f"{s} has the CRC {known[s]:#010x}, the module was built for {c:#010x}"
               for s, c in mod["crcs"].items() if s in known and known[s] != c]
        if self.exports:
            bad += [f"{s} is not exported, the module imports it" for s in mod["crcs"] if s not in self.exports]
        return bad

    def selfcheck(self, mod, listed, tmp):
        """(reasons to refuse, items verified, items unverified) from the self-check."""
        t = Path(tmp) / "tables.txt"
        t.write_text(mod["tables"])
        r = run(HERE / "check", t, self.btf, self.map, self.release)
        n = re.search(r"verified (\d+), unverified (\d+), mismatched (\d+)", r.stdout)
        bad = re.findall(r"selfcheck: refused: (.*)", r.stdout) + \
            re.findall(r"^\S+: \d+ bytes, the module reads \d+$", r.stdout, re.M)
        listed = any(re.fullmatch(re.escape(p) + "[0-9a-f]{12}", self.release) for p in listed)
        # check.c has no release list: apply the group's to a refusal for unverified items alone
        if n and n[3] == "0" and listed and f": -{ENODEV}" in r.stdout and len(bad) == 1:
            return [], int(n[1]), int(n[2])
        if r.returncode and not bad:
            bad = [f"the self-check did not run to its end (exit {r.returncode})"]
        return bad, int(n[1]) if n else 0, int(n[2]) if n else 0


def judge(kernel, mods, listed, tmp):
    """(verdict of one group's modules, lines)"""
    why = {}
    for m in MODULES:
        for b in kernel.loads(mods[m]):
            why.setdefault(b, []).append(m)
    if why:
        return "refuses", [f"the kernel refuses {', '.join(m)}: {b}" for b, m in why.items()]
    if kernel.missing:
        return "incomplete", [f"module_layout {kernel.layout:#010x} matches; no {' or '.join(kernel.missing)} here: "
                              "names, layouts and prototypes not checked"]
    bad, unverified, verified = [], 0, 0
    for m in MODULES:
        if mods[m]["tables"]:
            b, ok, n = kernel.selfcheck(mods[m], listed, tmp)
            bad += [f"the self-check of {m} refuses: {x}" for x in b]
            verified, unverified = verified + ok, unverified + n
    if bad:
        return "refuses", bad
    if unverified:
        return "warns", [f"{unverified} items unverified, accepted because the release is listed"]
    return "fits", [f"{verified} layouts and prototypes verified"]


def main(argv):
    every = "--all" in argv
    argv = [a for a in argv if a != "--all"]
    if len(argv) != 2:
        sys.exit(__doc__)
    loaders, kernels = Path(argv[0]), sorted(p.parent for p in Path(argv[1]).rglob("linux-version.txt"))
    if not kernels:
        sys.exit(f"{argv[1]}: no kernel folder (linux-version.txt)")
    if run("make", "-s", "-C", HERE, "check").returncode:
        sys.exit("check.c does not build")
    groups = json.loads((loaders / "loaders.json").read_text())["groups"]
    mods = {g["group"]: {m: module(loaders / g["group"] / f"{m}.ko") for m in MODULES} for g in groups}
    listed = {g["group"]: g["known_releases"] for g in groups}
    failed = 0
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        for d in kernels:
            k = Kernel(d)
            tried = [g["group"] for g in groups if re.search(g["uname_regex"], k.release)]
            known = bool(tried)
            if every or not known:
                tried += [g["group"] for g in reversed(groups) if g["group"] not in tried]
            verdict, taken, lines, crcs = "refuses", "", [], 0
            for name in tried:
                v, why = judge(k, mods[name], listed[name], tmp)
                lines += [f"    {name}: {v}"] + [f"        {w}" for w in why]
                if verdict == "refuses" and v != "refuses":
                    verdict, taken = v, name
                    crcs = len([s for s in mods[name]["quest_kexec"]["crcs"] if s != "module_layout" and
                                s not in k.crcs])
            if verdict == "fits" and not known:
                verdict = "warns"
            print(f"{d.relative_to(argv[1])}: {k.release}: {verdict}{' ' + taken if taken else ''}"
                  f"{'' if known else ' (release new to the map)'}")
            print("\n".join(lines))
            if crcs:
                print(f"    note: {crcs} other import CRCs of the loader not known for this kernel")
            failed += verdict not in ("fits", "warns")
    print(f"{len(kernels)} kernels, {len(kernels) - failed} accepted, {failed} not")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
