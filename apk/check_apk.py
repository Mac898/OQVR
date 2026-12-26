#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""check_apk.py: re-read a built APK entry by entry from its raw bytes and write its entry table.

    check_apk.py APK --package PKG --signer CERT_SHA256 [--label LABEL] [--expect NAME=FILE ...]
                 [--entries entries.json] [--manifest handoff-manifest.json]
    check_apk.py APK --print-package     the compiled manifest's package name (install.sh)

Checks (exit 1 on the first failure):
  - no zip64; AndroidManifest.xml, classes.dex and assets/oqvr/versions.json present; versions.json well formed
  - every stored entry's data starts on a 4096-byte boundary; every assets/qkx/ entry is stored
  - each entry's bytes read at its offset in the file have the sha256 of the entry as unzipped
  - each --expect NAME=FILE: the entry exists, is stored and has FILE's sha256
  - an APK signing block sits right before the central directory
  - the compiled manifest's package is PKG (and its application label LABEL, if given), and launch.sh and
    userfiles.sh each carry exactly one `PKG=` line, naming PKG
  - assets/oqvr/bin/{launch,after,collect,userfiles,wifinets,store}.sh and oqvr-volume.bin are stored, the last a static
    arm64 executable; with boot files, assets/oqvr/boot/ holds
    exactly the boot files, the loader map (loaders.json, loaders.txt), the loaders and helper modules it names and
    entries.txt, all stored, and entries.txt names every boot file, the scripts, each assets/qkx/ image and the
    firmware list (if any) with its true length and sha256; loader-params.txt is one line with execute=1; loaders.txt
    (format 2) and loaders.json (version 2) name the same loaders, helpers and kernels, every group has both helpers,
    and each file's sha256 is the map's
Writes entries.json (every entry: name, method, offset, length, sha256) and the handoff manifest (format
qkx-apk-manifest version 1: the APK's size and sha256, the signer, each assets/qkx/ image (role payload) and the
firmware list assets/oqvr/firmware.txt (role asset) with offset, length and sha256), the form the headset's userdata
handoff and its start-up script read.
"""
import argparse
import hashlib
import json
import os
import re
import struct
import sys
import zipfile

ALIGN = 4096
SIG_MAGIC = b"APK Sig Block 42"


def fail(msg):
    print(f"check_apk: FAIL {msg}")
    sys.exit(1)


def sha256_range(f, off, length):
    h = hashlib.sha256()
    f.seek(off)
    left = length
    while left:
        b = f.read(min(left, 1 << 20))
        if not b:
            fail(f"short read at {off}")
        h.update(b)
        left -= len(b)
    return h.hexdigest()


def sha256_file(path):
    with open(path, "rb") as f:
        return sha256_range(f, 0, os.path.getsize(path))


def eocd(f, size):
    tail = min(size, 65536 + 22)
    f.seek(size - tail)
    buf = f.read(tail)
    i = buf.rfind(b"PK\x05\x06")
    if i < 0:
        fail("no end of central directory")
    if buf.rfind(b"PK\x06\x06") >= 0 or buf.rfind(b"PK\x06\x07") >= 0:
        fail("zip64 records present")
    _, _, _, _, n, cd_size, cd_off, _ = struct.unpack("<IHHHHIIH", buf[i:i + 22])
    return n, cd_size, cd_off


SCRIPTS = ("launch.sh", "after.sh", "collect.sh", "userfiles.sh", "wifinets.sh", "store.sh", "oqvr-volume.bin")
VOLUME_TOOL = "assets/oqvr/bin/oqvr-volume.bin"
FW_LIST = "assets/oqvr/firmware.txt"
BOOT_FILES = ("kernel.img", "initramfs.img", "boot.dtb", "loader-params.txt", "loaders.json", "loaders.txt")
HELPERS = ("ion_secmap", "marker_read")

# An Android package name as the build, the root scripts and the loader accept it (the loader also caps it at 128).
PACKAGE_RE = re.compile(r"[a-z][a-z0-9_]*(\.[a-z0-9_]+)+")
PKG_SCRIPTS = ("launch.sh", "userfiles.sh")     # the root scripts that carry the package (one `PKG=` line each)


def axml_strings(b, off):
    """The string pool chunk at off of a binary XML file: its strings (UTF-8 or UTF-16)."""
    typ, hsize, size, count, _, flags, start = struct.unpack_from("<HHIIIII", b, off)
    if typ != 0x0001:
        fail("AndroidManifest.xml: no string pool")
    utf8 = bool(flags & 0x100)
    out = []
    for i in range(count):
        o = off + start + struct.unpack_from("<I", b, off + hsize + 4 * i)[0]
        if utf8:
            o += 2 if b[o] & 0x80 else 1                # the character count, then the byte count
            n = b[o]
            if n & 0x80:
                n = ((n & 0x7f) << 8) | b[o + 1]
                o += 1
            o += 1
            out.append(b[o:o + n].decode("utf-8"))
        else:
            n = struct.unpack_from("<H", b, o)[0]
            o += 2
            if n & 0x8000:
                n = ((n & 0x7fff) << 16) | struct.unpack_from("<H", b, o)[0]
                o += 2
            out.append(b[o:o + 2 * n].decode("utf-16-le"))
    return out


def manifest_facts(b):
    """(package, application label) of a compiled AndroidManifest.xml: the <manifest> element's package attribute
    and the <application> element's android:label (a plain string), None for a missing one."""
    if len(b) < 8 or struct.unpack_from("<HH", b, 0) != (0x0003, 8):
        fail("AndroidManifest.xml: not a binary XML file")
    strings, off, pkg, label = None, 8, None, None
    try:
        while off + 8 <= len(b):
            typ, hsize, size = struct.unpack_from("<HHI", b, off)
            if size < 8:
                break
            if typ == 0x0001:
                strings = axml_strings(b, off)
            elif typ == 0x0102 and strings is not None:
                name = strings[struct.unpack_from("<I", b, off + 20)[0]]
                astart, asize, acount = struct.unpack_from("<HHH", b, off + 24)
                for i in range(acount):
                    a = off + 16 + astart + i * asize
                    _, an, raw = struct.unpack_from("<III", b, a)
                    value = strings[raw] if raw != 0xFFFFFFFF else None
                    if name == "manifest" and strings[an] == "package":
                        pkg = value
                    elif name == "application" and strings[an] == "label":
                        label = value
            off += size
    except (struct.error, IndexError, UnicodeDecodeError):
        fail("AndroidManifest.xml: unreadable")
    return pkg, label


def check_package(z, package, label):
    """The package everywhere it is named: the compiled manifest's package (and the application label, if given)
    and the one `PKG=` line of each root script that checks paths against it."""
    if not PACKAGE_RE.fullmatch(package) or len(package) > 128:
        fail(f"package {package!r} is not a package name")
    pkg, lab = manifest_facts(z.read("AndroidManifest.xml"))
    if pkg != package:
        fail(f"AndroidManifest.xml names package {pkg!r}, not {package}")
    if label is not None and lab != label:
        fail(f"AndroidManifest.xml's application label is {lab!r}, not {label!r}")
    for s in PKG_SCRIPTS:
        lines = [l for l in z.read("assets/oqvr/bin/" + s).decode("utf-8").splitlines() if l.startswith("PKG=")]
        if lines != ["PKG=" + package]:
            fail(f"assets/oqvr/bin/{s}: its PKG line is {lines!r}, not PKG={package}")


def check_loader_map(z, by_name):
    """loaders.txt (the root script's map, format 2) = loaders.json (version 2); every loader and helper module it
    names is in the APK with that sha256, every group has both helpers (its own, or the top-level pair of the one-loader
    layout). Returns the asset names of the loaders and helpers."""
    try:
        m = json.loads(z.read("assets/oqvr/boot/loaders.json"))
        lines = z.read("assets/oqvr/boot/loaders.txt").decode("ascii").splitlines()
    except (KeyError, ValueError, UnicodeDecodeError):
        fail("the loader map is missing or unreadable")
    if not lines or lines[0] != "oqvr-loaders 2":
        fail("loaders.txt: bad first line (format 2 needed)")
    if not isinstance(m, dict) or m.get("format") != "open-quest-vr-loaders" or m.get("version") != 2:
        fail("loaders.json: not an open-quest-vr-loaders version 2 map")
    want, files = [], []
    try:
        for g in m["groups"]:
            want.append("group %s oqvr/boot/%s %s" % (g["name"], g["file"], g["sha256"]))
            files.append((f"loader {g['name']}", g["file"], g["sha256"]))
            if sorted(g["helpers"]) != sorted(HELPERS):
                fail(f"group {g['name']}: needs exactly the helpers {', '.join(HELPERS)}")
            for k in HELPERS:
                h = g["helpers"][k]
                if h["file"] not in (f"helpers/{g['name']}/{k}.ko", f"{k}.ko"):
                    fail(f"group {g['name']}: helper {k} at {h['file']}")
                want.append("helper %s %s oqvr/boot/%s %s" % (g["name"], k, h["file"], h["sha256"]))
                files.append((f"group {g['name']} helper {k}", h["file"], h["sha256"]))
        want += ["kernel %s %s %s" % (k["release"], k["kernel_version_sha256"] or "-", k["group"]) for k in m["kernels"]]
    except (KeyError, TypeError):
        fail("loaders.json: a group or kernel row lacks a field")
    if lines[1:] != want:
        fail("loaders.txt differs from loaders.json")
    assets = set()
    for what, f, sha in files:
        n = "assets/oqvr/boot/" + f
        if n not in by_name or by_name[n]["sha256"] != sha:
            fail(f"{what}: {n} missing or not the map's sha256")
        assets.add(n)
    return assets


def check_volume_tool(b):
    """The volume tool: a static little-endian 64-bit ARM ELF executable (no program interpreter), as the headset's
    Android runs it through su."""
    if len(b) < 64 or b[:4] != b"\x7fELF" or b[4] != 2 or b[5] != 1:
        fail(f"{VOLUME_TOOL}: not a 64-bit little-endian ELF")
    e_type, e_machine = struct.unpack_from("<HH", b, 16)
    phoff, = struct.unpack_from("<Q", b, 32)
    phentsize, phnum = struct.unpack_from("<HH", b, 54)
    if e_type != 2 or e_machine != 183:
        fail(f"{VOLUME_TOOL}: not an arm64 executable")
    for i in range(phnum):
        o = phoff + i * phentsize
        if o + 4 > len(b):
            fail(f"{VOLUME_TOOL}: program headers out of range")
        if struct.unpack_from("<I", b, o)[0] == 3:
            fail(f"{VOLUME_TOOL}: dynamically linked (has a program interpreter)")


def check_launch_assets(z, by_name):
    """The launch's assets: the root script, stored; with boot files, every one stored and listed in entries.txt with
    its true length and sha256 (the root script copies each out of the installed APK at its offset and checks it
    against that list), every assets/qkx/ image listed too, and nothing listed that is not in the APK."""
    for s in SCRIPTS:
        script = by_name.get("assets/oqvr/bin/" + s)
        if script is None or script["method"] != "stored":
            fail(f"assets/oqvr/bin/{s} missing or not stored")
    extra = [n for n in by_name if n.startswith("assets/oqvr/bin/") and n[len("assets/oqvr/bin/"):] not in SCRIPTS]
    if extra:
        fail(f"unexpected scripts {sorted(extra)}")
    ent = by_name.get("assets/oqvr/boot/entries.txt")
    boot = [n for n in by_name if n.startswith("assets/oqvr/boot/")]
    if ent is None:
        if boot:
            fail("boot files without assets/oqvr/boot/entries.txt")
        return
    if ent["method"] != "stored":
        fail("entries.txt not stored")
    lines = z.read("assets/oqvr/boot/entries.txt").decode("ascii").splitlines()
    if not lines or lines[0] != "oqvr-boot-entries 1":
        fail("entries.txt: bad first line")
    slots = [l.split() for l in lines if l.startswith("user_slot ")]
    if len(slots) != 1 or not slots[0][1].isdigit() or not 0 < int(slots[0][1]) <= 1 << 20:
        fail("entries.txt: no single user_slot")
    listed = {}
    for l in lines[1:]:
        w = l.split()
        if w[0] == "file":
            if len(w) != 4 or w[1] in listed:
                fail(f"entries.txt: bad line {l!r}")
            listed[w[1]] = (int(w[2]), w[3])
    loaders = check_loader_map(z, by_name)
    want = {"assets/oqvr/boot/" + f for f in BOOT_FILES} | {"assets/oqvr/bin/" + s for s in SCRIPTS} | \
        {n for n in by_name if n.startswith("assets/qkx/") or n == FW_LIST} | loaders
    if {"assets/" + n for n in listed} != want:
        fail(f"entries.txt lists {sorted(listed)}, the APK has {sorted(want)}")
    for n, (length, sha) in listed.items():
        r = by_name["assets/" + n]
        if r["method"] != "stored" or r["length"] != length or r["sha256"] != sha:
            fail(f"entries.txt: {n} differs from the APK's entry")
    if set(boot) != {"assets/oqvr/boot/" + f for f in BOOT_FILES} | {"assets/oqvr/boot/entries.txt"} | loaders:
        fail(f"unexpected boot files {sorted(boot)}")
    params = z.read("assets/oqvr/boot/loader-params.txt").decode("ascii")
    if len(params.splitlines()) != 1 or "execute=1" not in params.split():
        fail("loader-params.txt is not one line with execute=1")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("apk")
    ap.add_argument("--print-package", action="store_true", help="print the manifest's package and stop")
    ap.add_argument("--package")
    ap.add_argument("--label")
    ap.add_argument("--signer")
    ap.add_argument("--version-code", type=int, default=1)
    ap.add_argument("--version-name", default="")
    ap.add_argument("--expect", action="append", default=[])
    ap.add_argument("--entries")
    ap.add_argument("--manifest")
    a = ap.parse_args()
    if a.print_package:
        with zipfile.ZipFile(a.apk) as z:
            pkg, _ = manifest_facts(z.read("AndroidManifest.xml"))
        if pkg is None or not PACKAGE_RE.fullmatch(pkg):
            fail(f"AndroidManifest.xml: package {pkg!r} is not a package name")
        print(pkg)
        return
    if not a.package or not a.signer:
        ap.error("--package and --signer are required")

    size = os.path.getsize(a.apk)
    if size >= 1 << 32:
        fail("APK is 4 GiB or more")
    expect = {}
    for e in a.expect:
        n, p = e.split("=", 1)
        expect[n] = sha256_file(p)

    rows = []
    with open(a.apk, "rb") as f, zipfile.ZipFile(a.apk) as z:
        n, cd_size, cd_off = eocd(f, size)
        f.seek(cd_off - 24)
        footer = f.read(24)
        if footer[8:] != SIG_MAGIC:
            fail("no APK signing block before the central directory")
        names = [i.filename for i in z.infolist()]
        if len(names) != len(set(names)):
            fail("duplicate entry names")
        for need in ("AndroidManifest.xml", "classes.dex", "assets/oqvr/versions.json"):
            if need not in names:
                fail(f"{need} missing")
        for info in z.infolist():
            f.seek(info.header_offset)
            h = f.read(30)
            if h[:4] != b"PK\x03\x04":
                fail(f"{info.filename}: bad local header")
            fn_len, ex_len = struct.unpack("<HH", h[26:30])
            off = info.header_offset + 30 + fn_len + ex_len
            stored = info.compress_type == zipfile.ZIP_STORED
            if stored and info.filename.startswith("assets/") and off % ALIGN:
                fail(f"{info.filename}: stored data at {off}, not {ALIGN}-aligned")
            if info.filename.startswith("assets/qkx/") and not stored:
                fail(f"{info.filename}: not stored")
            hz = hashlib.sha256()
            with z.open(info) as e:
                for b in iter(lambda: e.read(1 << 20), b""):
                    hz.update(b)
            digest = hz.hexdigest()
            if stored:
                if sha256_range(f, off, info.file_size) != digest:
                    fail(f"{info.filename}: bytes at offset {off} differ from the entry")
            if info.filename in expect and (not stored or expect[info.filename] != digest):
                fail(f"{info.filename}: not the expected file (stored={stored})")
            rows.append({"name": info.filename, "method": "stored" if stored else "deflated",
                         "offset": off if stored else None, "length": info.file_size, "sha256": digest})
        for name in expect:
            if name not in names:
                fail(f"{name} missing")
        v = json.loads(z.read("assets/oqvr/versions.json"))
        if v.get("format") != "open-quest-vr-versions" or not isinstance(v.get("approved"), list) \
                or "untested_warning" not in v:
            fail("assets/oqvr/versions.json is not a versions list")
        check_launch_assets(z, {r["name"]: r for r in rows})
        check_package(z, a.package, a.label)
        check_volume_tool(z.read(VOLUME_TOOL))
    apk_sha = sha256_file(a.apk)
    payloads = [{"name": r["name"], "role": "payload" if r["name"].startswith("assets/qkx/") else "asset",
                 "fs_type": "squashfs" if r["name"].endswith(".sqfs") else "raw",
                 "offset": r["offset"], "length": r["length"], "sha256": r["sha256"]}
                for r in rows if r["name"].startswith("assets/qkx/") or (r["name"] == FW_LIST and r["offset"])]
    manifest = {"format": "qkx-apk-manifest", "version": 1, "package": a.package, "versionCode": a.version_code,
                "versionName": a.version_name, "signer_cert_sha256": a.signer.strip().lower(), "block_size": ALIGN,
                "apks": [{"name": "base.apk", "size": size, "sha256": apk_sha, "entries": payloads}]}
    if a.entries:
        with open(a.entries, "w") as f:
            json.dump({"apk": os.path.basename(a.apk), "size": size, "sha256": apk_sha, "entries": rows}, f, indent=1)
            f.write("\n")
    if a.manifest:
        with open(a.manifest, "w") as f:
            json.dump(manifest, f, indent=1)
            f.write("\n")
    images = sum(1 for p in payloads if p["role"] == "payload")
    print(f"check_apk: ok {len(rows)} entries, {images} image(s), {size} bytes, versions rows "
          f"{len(v['approved'])}")


if __name__ == "__main__":
    main()
