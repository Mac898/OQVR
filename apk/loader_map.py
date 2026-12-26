#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""loader_map.py: stage the Launch's boot files with the kexec loader map (apk/build.sh runs it on the host).

    loader_map.py BOOT STAGE [--versions versions.json] [--kernels "PATTERN[=PROC_VERSION_SHA256] ..."]
                             [--build-map DIR [--allow-unreviewed]]

BOOT holds kernel.img, initramfs.img, boot.dtb, loader-params.txt and the loaders with their helper modules
(ion_secmap.ko, marker_read.ko: they must match the running kernel like the loader does), in one of three layouts:
  - several loaders, normalised: loaders.json (the form this script writes) with loaders/<group>.ko and
    helpers/<group>/ion_secmap.ko, helpers/<group>/marker_read.ko for every group it names;
  - several loaders from a kernel build's map (--build-map DIR): DIR/loaders.json (schema 1: a `groups` list, each
    with `group`, `release_prefix`, `uname_regex`, `loader` and `helpers` with their sha256 and review state) and
    DIR/<group>/{quest_kexec,ion_secmap,marker_read}.ko, or each file at its `asset` path under DIR (a release
    directory's loader/<group>/). Every group's loader and helpers must be reviewed
    (`review` "reviewed" or "passed"), unless --allow-unreviewed (a development build; the map then lists them under
    "unreviewed"). Each group gets the kernel row `release_prefix*`, in the map's order. BOOT's own quest_kexec.ko,
    marker_read.ko and ion_secmap.ko, if any, are not used;
  - one loader: quest_kexec.ko, marker_read.ko and ion_secmap.ko (no loaders.json). Its map gets one group,
    "default", for the kernels given by --kernels, or else for the kernel_release (and kernel_version_sha256) of every
    versions.json row whose loader is "default".
STAGE (made empty first) receives the boot files, the loaders and helpers, loaders.json (normalised) and loaders.txt,
the same map in lines for the root script:

    oqvr-loaders 2
    group NAME ASSET SHA256                      ASSET: oqvr/boot/loaders/NAME.ko, or oqvr/boot/quest_kexec.ko
    helper NAME ion_secmap ASSET SHA256          ASSET: oqvr/boot/helpers/NAME/ion_secmap.ko, or oqvr/boot/ion_secmap.ko
    helper NAME marker_read ASSET SHA256         the same for marker_read.ko
    kernel PATTERN VSHA|- NAME                   PATTERN: a `uname -r` value, `*` matching any run of characters;
                                                 VSHA: the sha256 of /proc/version the kernel must also have, or -

loaders.json (normalised, version 2):
    {"format": "open-quest-vr-loaders", "version": 2,
     "groups": [{"name": "NAME", "sha256": "SHA256", "file": "loaders/NAME.ko",
                 "helpers": {"ion_secmap": {"file": "helpers/NAME/ion_secmap.ko", "sha256": "SHA256"},
                             "marker_read": {"file": "helpers/NAME/marker_read.ko", "sha256": "SHA256"}}}],
     "kernels": [{"release": "PATTERN", "kernel_version_sha256": "" | "SHA256", "group": "NAME"}]}
The kernels are tried in order; the first loader that passes its self-check on the running kernel is used, with its
group's helpers. Every file must have the sha256 the map gives. Exit 1 with a message on any error.
"""
import argparse
import hashlib
import json
import re
import shutil
import sys
from pathlib import Path

FIXED = ("kernel.img", "initramfs.img", "boot.dtb", "loader-params.txt")
HELPERS = ("ion_secmap", "marker_read")
NAME = re.compile(r"[A-Za-z0-9_.-]{1,32}")
PATTERN = re.compile(r"[A-Za-z0-9._+*-]{1,96}")
SHA = re.compile(r"[0-9a-f]{64}")
MAX_GROUPS = 32
REVIEWED = ("reviewed", "passed")


def die(msg):
    print(f"loader_map: {msg}")
    sys.exit(1)


def sha256(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def check_file(locate, rel, want, what):
    f = locate(rel)
    if not f.is_file():
        die(f"{what}: {rel} missing")
    got = sha256(f)
    if got != want:
        die(f"{what}: {rel} has sha256 {got}, the map says {want}")


def check_map(m, locate):
    """The normalised map as rows: [(name, file, sha, {helper: (file, sha)})], [(pattern, vsha, name)]. Every file is
    checked where locate(its staged path) says."""
    if not isinstance(m, dict) or m.get("format") != "open-quest-vr-loaders":
        die("loaders.json: not an open-quest-vr-loaders map")
    if m.get("version") != 2:
        die("loaders.json: version 2 needed (version 1 has no per-group helpers)")
    groups, kernels, seen = [], [], set()
    for g in m.get("groups") or []:
        if not isinstance(g, dict):
            die(f"loaders.json: bad group {g!r}")
        name, s, rel = g.get("name", ""), g.get("sha256", ""), g.get("file", "")
        if not NAME.fullmatch(name) or name in seen or not SHA.fullmatch(s) or \
                rel not in (f"loaders/{name}.ko", "quest_kexec.ko"):
            die(f"loaders.json: bad group {g!r}")
        seen.add(name)
        check_file(locate, rel, s, f"group {name}")
        hs = g.get("helpers")
        if not isinstance(hs, dict) or sorted(hs) != sorted(HELPERS):
            die(f"group {name}: needs exactly the helpers {', '.join(HELPERS)}")
        helpers = {}
        for k in HELPERS:
            h = hs[k]
            hrel, hsha = (h.get("file", ""), h.get("sha256", "")) if isinstance(h, dict) else ("", "")
            if not SHA.fullmatch(hsha) or hrel not in (f"helpers/{name}/{k}.ko", f"{k}.ko"):
                die(f"group {name}: bad helper {k} {h!r}")
            check_file(locate, hrel, hsha, f"group {name} helper {k}")
            helpers[k] = (hrel, hsha)
        groups.append((name, rel, s, helpers))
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
    for f in ("quest_kexec.ko",) + tuple(f"{k}.ko" for k in HELPERS):
        if not (boot / f).is_file():
            die(f"BOOT lacks {f}")
    return {"format": "open-quest-vr-loaders", "version": 2,
            "groups": [{"name": "default", "sha256": sha256(boot / "quest_kexec.ko"), "file": "quest_kexec.ko",
                        "helpers": {k: {"file": f"{k}.ko", "sha256": sha256(boot / f"{k}.ko")} for k in HELPERS}}],
            "kernels": rows}


def map_file(d, group, module, entry):
    """A build map's module: DIR/<group>/<module>.ko (a kernel build's loader directory), else the entry's asset path
    under DIR (a release directory: loader/<group>/<module>.ko)."""
    own = d / group / f"{module}.ko"
    asset = entry.get("asset")
    if own.is_file() or not isinstance(asset, str):
        return own
    parts = asset.split("/")
    if parts[-1] != f"{module}.ko" or any(p in ("", ".", "..") for p in parts) or group not in parts[:-1]:
        die(f"--build-map: group {group}: asset {asset!r} is not a path under the map's directory for its group")
    return d.joinpath(*parts)


def build_map(d, allow_unreviewed):
    """A kernel build's map (schema 1) -> (the normalised map, {staged path: source path}, [unreviewed groups])."""
    try:
        m = json.loads((d / "loaders.json").read_text())
    except (OSError, ValueError) as e:
        die(f"--build-map: {d}/loaders.json unreadable ({e})")
    if not isinstance(m, dict) or m.get("schema") != 1 or not isinstance(m.get("groups"), list):
        die("--build-map: not a schema 1 map with a groups list")
    groups, kernels, sources, unreviewed, seen = [], [], {}, [], set()
    for g in m["groups"]:
        if not isinstance(g, dict):
            die(f"--build-map: bad group {g!r}")
        name, prefix, rx = g.get("group", ""), g.get("release_prefix", ""), g.get("uname_regex", "")
        if not NAME.fullmatch(name) or name in seen or not PATTERN.fullmatch(prefix + "*") or "*" in prefix:
            die(f"--build-map: bad group {name!r} / release_prefix {prefix!r}")
        seen.add(name)
        try:
            ok = re.fullmatch(rx, prefix + "0123456789ab") is not None
        except re.error:
            ok = False
        if not ok:
            die(f"--build-map: group {name}: uname_regex {rx!r} does not match its release_prefix")
        lo, hs = g.get("loader"), g.get("helpers")
        if not isinstance(lo, dict) or not SHA.fullmatch(lo.get("sha256", "")):
            die(f"--build-map: group {name}: no loader sha256")
        if not isinstance(hs, dict) or any(not isinstance(hs.get(k), dict) or not SHA.fullmatch(hs[k].get("sha256", ""))
                                           for k in HELPERS):
            die(f"--build-map: group {name}: needs both helpers ({', '.join(HELPERS)}) with their sha256")
        if g.get("review") not in REVIEWED or hs.get("review") not in REVIEWED:
            if not allow_unreviewed:
                die(f"--build-map: group {name}: loader review {g.get('review')!r}, helpers review "
                    f"{hs.get('review')!r}: not reviewed (--allow-unreviewed for a development build)")
            unreviewed.append(name)
        sources[f"loaders/{name}.ko"] = map_file(d, name, "quest_kexec", lo)
        helpers = {}
        for k in HELPERS:
            sources[f"helpers/{name}/{k}.ko"] = map_file(d, name, k, hs[k])
            helpers[k] = {"file": f"helpers/{name}/{k}.ko", "sha256": hs[k]["sha256"]}
        groups.append({"name": name, "sha256": lo["sha256"], "file": f"loaders/{name}.ko", "helpers": helpers})
        kernels.append({"release": prefix + "*", "kernel_version_sha256": "", "group": name})
    return {"format": "open-quest-vr-loaders", "version": 2, "groups": groups, "kernels": kernels}, sources, unreviewed


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("boot")
    ap.add_argument("stage")
    ap.add_argument("--versions", default="")
    ap.add_argument("--kernels", default="")
    ap.add_argument("--build-map", default="")
    ap.add_argument("--allow-unreviewed", action="store_true")
    a = ap.parse_args()
    boot, stage = Path(a.boot), Path(a.stage)
    for f in FIXED:
        if not (boot / f).is_file():
            die(f"BOOT lacks {f}")
    unreviewed = []
    locate = lambda rel: boot / rel     # where a staged loader or helper comes from
    if a.build_map:
        if a.kernels or (boot / "loaders.json").exists() or (boot / "loaders").exists() or (boot / "helpers").exists():
            die("--build-map takes the loaders from the build's map only (no --kernels, no loaders in BOOT)")
        unused = [f for f in ("quest_kexec.ko",) + tuple(f"{k}.ko" for k in HELPERS) if (boot / f).exists()]
        if unused:
            print(f"loader_map: BOOT's {', '.join(unused)} not used (the build map's per-group files are)")
        m, sources, unreviewed = build_map(Path(a.build_map), a.allow_unreviewed)
        locate = lambda rel: sources[rel]
        groups, kernels = check_map(m, locate)
    elif (boot / "loaders.json").exists():
        for f in ("quest_kexec.ko",) + tuple(f"{k}.ko" for k in HELPERS):
            if (boot / f).exists():
                die(f"BOOT has both loaders.json and a top-level {f}: several loaders carry their helpers per group")
        if a.kernels:
            die("--kernels is for a build with one loader")
        m = json.loads((boot / "loaders.json").read_text())
        for g in m.get("groups") or []:
            if isinstance(g, dict) and g.get("file") == "quest_kexec.ko":
                die("loaders.json: a group file must be loaders/<name>.ko")
        groups, kernels = check_map(m, locate)
        listed = {rel for _, rel, _, _ in groups} | {h[0] for *_, hs in groups for h in hs.values()}
        extra = sorted(str(p.relative_to(boot)) for sub in ("loaders", "helpers") if (boot / sub).is_dir()
                       for p in (boot / sub).rglob("*") if p.is_file() and str(p.relative_to(boot)) not in listed)
        if extra:
            die(f"BOOT holds loader files the map does not name: {extra}")
    else:
        if not (boot / "quest_kexec.ko").is_file():
            die("BOOT lacks quest_kexec.ko (one loader), loaders.json (several) or --build-map")
        m = single_map(boot, a.versions, a.kernels)
        groups, kernels = check_map(m, locate)

    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True)
    for f in FIXED:
        shutil.copyfile(boot / f, stage / f)
    for name, rel, s, helpers in groups:
        for r, want in [(rel, s)] + list(helpers.values()):
            (stage / r).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(locate(r), stage / r)
            if sha256(stage / r) != want:
                die(f"{r}: changed while copying")
    norm = {"format": "open-quest-vr-loaders", "version": 2,
            "groups": [{"name": n, "sha256": s, "file": rel,
                        "helpers": {k: {"file": hrel, "sha256": hsha} for k, (hrel, hsha) in hs.items()}}
                       for n, rel, s, hs in groups],
            "kernels": [{"release": p, "kernel_version_sha256": "" if v == "-" else v, "group": n}
                        for p, v, n in kernels]}
    if unreviewed:
        norm["unreviewed"] = unreviewed
    (stage / "loaders.json").write_text(json.dumps(norm, indent=1) + "\n")
    (stage / "loaders.txt").write_text(map_text(norm))
    print(f"loader_map: {len(groups)} loader(s) with their helpers, {len(kernels)} kernel row(s)"
          + (f"; WARNING not reviewed: {' '.join(unreviewed)}" if unreviewed else ""))


def map_text(norm):
    """loaders.txt for a normalised map (check_apk.py compares the APK's with this)."""
    out = "oqvr-loaders 2\n"
    for g in norm["groups"]:
        out += f"group {g['name']} oqvr/boot/{g['file']} {g['sha256']}\n"
        for k in HELPERS:
            h = g["helpers"][k]
            out += f"helper {g['name']} {k} oqvr/boot/{h['file']} {h['sha256']}\n"
    return out + "".join(f"kernel {k['release']} {k['kernel_version_sha256'] or '-'} {k['group']}\n"
                         for k in norm["kernels"])


if __name__ == "__main__":
    main()
