#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""loader_map.py: stage the Launch's boot files with the kexec loader map (apk/build.sh runs it on the host).

    loader_map.py BOOT STAGE [--versions versions.json] [--kernels "PATTERN[=PROC_VERSION_SHA256] ..."]

BOOT holds kernel.img, initramfs.img, boot.dtb, marker_read.ko, ion_secmap.ko, loader-params.txt and either
  - several loaders: loaders.json and loaders/<group>.ko for every group it names, or
  - one loader: quest_kexec.ko (no loaders.json). Its map gets one group, "default", for the kernels given by
    --kernels, or else for the kernel_release (and kernel_version_sha256) of every versions.json row whose loader is
    "default".
STAGE (made empty first) receives the boot files, the loaders, loaders.json (normalised: every group with its file)
and loaders.txt, the same map in lines for the root script:

    oqvr-loaders 1
    group NAME ASSET SHA256          ASSET: oqvr/boot/loaders/NAME.ko, or oqvr/boot/quest_kexec.ko for "default"
    kernel PATTERN VSHA|- NAME       PATTERN: a `uname -r` value, `*` matching any run of characters; VSHA: the
                                     sha256 of /proc/version the kernel must also have, or - for any

loaders.json:
    {"format": "open-quest-vr-loaders", "version": 1,
     "groups": [{"name": "NAME", "sha256": "SHA256"}],
     "kernels": [{"release": "PATTERN", "kernel_version_sha256": "" | "SHA256", "group": "NAME"}]}
The kernels are tried in order; the first loader that passes its self-check on the running kernel is used. Every
group's file must have the sha256 the map gives. Exit 1 with a message on any error.
"""
import argparse
import hashlib
import json
import re
import shutil
import sys
from pathlib import Path

FIXED = ("kernel.img", "initramfs.img", "boot.dtb", "marker_read.ko", "ion_secmap.ko", "loader-params.txt")
NAME = re.compile(r"[A-Za-z0-9_.-]{1,32}")
PATTERN = re.compile(r"[A-Za-z0-9._+*-]{1,96}")
SHA = re.compile(r"[0-9a-f]{64}")
MAX_GROUPS = 32


def die(msg):
    print(f"loader_map: {msg}")
    sys.exit(1)


def sha256(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def check_map(m, boot):
    """The map as normalised rows: [(name, asset, sha)], [(pattern, vsha, name)]."""
    if not isinstance(m, dict) or m.get("format") != "open-quest-vr-loaders" or m.get("version") != 1:
        die("loaders.json: not an open-quest-vr-loaders version 1 map")
    groups, kernels, seen = [], [], set()
    for g in m.get("groups") or []:
        name, s = g.get("name", ""), g.get("sha256", "")
        if not NAME.fullmatch(name) or name in seen or not SHA.fullmatch(s):
            die(f"loaders.json: bad group {g!r}")
        seen.add(name)
        rel = "quest_kexec.ko" if g.get("file") == "quest_kexec.ko" else f"loaders/{name}.ko"
        f = boot / rel
        if not f.is_file():
            die(f"group {name}: {rel} missing")
        if sha256(f) != s:
            die(f"group {name}: {rel} has sha256 {sha256(f)}, the map says {s}")
        groups.append((name, rel, s))
    if not groups or len(groups) > MAX_GROUPS:
        die(f"loaders.json: 1 to {MAX_GROUPS} groups needed")
    for k in m.get("kernels") or []:
        pat, vs, name = k.get("release", ""), k.get("kernel_version_sha256", ""), k.get("group", "")
        if not PATTERN.fullmatch(pat) or pat.strip("*") == "" or name not in seen or not (vs == "" or SHA.fullmatch(vs)):
            die(f"loaders.json: bad kernel row {k!r}")
        kernels.append((pat, vs or "-", name))
    if not kernels:
        die("loaders.json: no kernel rows")
    unused = seen - {k[2] for k in kernels}
    if unused:
        die(f"loaders.json: groups no kernel row names: {sorted(unused)}")
    return groups, kernels


def single_map(boot, versions, kernels):
    rows = []
    if kernels:
        for w in kernels.split():
            pat, _, vs = w.partition("=")
            rows.append({"release": pat, "kernel_version_sha256": vs, "group": "default"})
    elif versions:
        v = json.loads(Path(versions).read_text())
        for r in v.get("approved") or []:
            if r.get("loader") == "default" and r.get("kernel_release"):
                rows.append({"release": r["kernel_release"], "kernel_version_sha256": r.get("kernel_version_sha256", ""),
                             "group": "default"})
    if not rows:
        die("one loader but no kernel for it: give --kernels or a versions.json row with loader \"default\"")
    return {"format": "open-quest-vr-loaders", "version": 1,
            "groups": [{"name": "default", "sha256": sha256(boot / "quest_kexec.ko"), "file": "quest_kexec.ko"}],
            "kernels": rows}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("boot")
    ap.add_argument("stage")
    ap.add_argument("--versions", default="")
    ap.add_argument("--kernels", default="")
    a = ap.parse_args()
    boot, stage = Path(a.boot), Path(a.stage)
    for f in FIXED:
        if not (boot / f).is_file():
            die(f"BOOT lacks {f}")
    multi = (boot / "loaders.json").exists()
    if multi:
        if (boot / "quest_kexec.ko").exists():
            die("BOOT has both loaders.json and quest_kexec.ko: give one")
        if a.kernels:
            die("--kernels is for a build with one loader")
        m = json.loads((boot / "loaders.json").read_text())
        for g in m.get("groups") or []:
            if isinstance(g, dict) and g.get("file") == "quest_kexec.ko":
                die("loaders.json: a group file must be loaders/<name>.ko")
        listed = {f"{g.get('name')}.ko" for g in m.get("groups") or [] if isinstance(g, dict)}
        extra = sorted(p.name for p in (boot / "loaders").glob("*") if p.name not in listed) \
            if (boot / "loaders").is_dir() else []
        if extra:
            die(f"loaders/ holds files the map does not name: {extra}")
    else:
        if not (boot / "quest_kexec.ko").is_file():
            die("BOOT lacks quest_kexec.ko (one loader) or loaders.json (several)")
        m = single_map(boot, a.versions, a.kernels)
    groups, kernels = check_map(m, boot)

    if stage.exists():
        shutil.rmtree(stage)
    (stage / "loaders").mkdir(parents=True)
    for f in FIXED:
        shutil.copyfile(boot / f, stage / f)
    for name, rel, s in groups:
        shutil.copyfile(boot / rel, stage / rel)
        if sha256(stage / rel) != s:
            die(f"{rel}: changed while copying")
    if not any((stage / "loaders").iterdir()):
        (stage / "loaders").rmdir()
    norm = {"format": "open-quest-vr-loaders", "version": 1,
            "groups": [{"name": n, "sha256": s, "file": rel} for n, rel, s in groups],
            "kernels": [{"release": p, "kernel_version_sha256": "" if v == "-" else v, "group": n}
                        for p, v, n in kernels]}
    (stage / "loaders.json").write_text(json.dumps(norm, indent=1) + "\n")
    (stage / "loaders.txt").write_text("oqvr-loaders 1\n" + "".join(
        f"group {n} oqvr/boot/{rel} {s}\n" for n, rel, s in groups) + "".join(
        f"kernel {p} {v} {n}\n" for p, v, n in kernels))
    print(f"loader_map: {len(groups)} loader(s), {len(kernels)} kernel row(s)")


if __name__ == "__main__":
    main()
