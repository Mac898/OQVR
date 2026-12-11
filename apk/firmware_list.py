#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""firmware_list.py: the APK's firmware list (apk/build.sh FIRMWARE=) from the firmware files Linux loads.

    firmware_list.py SOURCE OUT [--plan bringup.plan]

SOURCE is one of:
  - a modules tarball (kernel/build.sh's form) or a root image (rootfs.sqfs, read with unsquashfs): every regular
    file under lib/modules/<release>/firmware/
  - a directory: every regular file under it
OUT gets `oqvr-firmware 1`, then one `fw NAME SHA256` line per file, sorted by NAME (relative to the firmware
directory). The app checks the headset's own files against this list and copies only those that match.
--plan adds one `bt SHA256` line per digest of the plan's `fw_sha256=` parameter of btqca (the Bluetooth patch and NVM
files the kernel may download; their names carry the chip's ROM version, so the list holds digests only), sorted.
The plan is the only source of those digests: the bring-up uses a Bluetooth file only if its digest is a `bt` line,
and the kernel checks it once more against the parameter itself.
apk/firmware.txt is the list for the kernel the release ships.
"""
import hashlib
import os
import re
import subprocess
import sys
import tarfile

FW = re.compile(r"^(?:\./)?lib/modules/[^/]+/firmware/(.+)$")


def from_dir(root):
    for dp, _, fn in os.walk(root):
        for n in fn:
            p = os.path.join(dp, n)
            if os.path.isfile(p) and not os.path.islink(p):
                with open(p, "rb") as f:
                    yield os.path.relpath(p, root), f.read()


def from_tar(path):
    with tarfile.open(path, "r:*") as t:
        for m in t:
            g = FW.match(m.name)
            if g and m.isreg():
                yield g.group(1), t.extractfile(m).read()


def from_squashfs(path):
    ls = subprocess.run(["unsquashfs", "-lls", path], capture_output=True, text=True, check=True).stdout
    for line in ls.splitlines():
        g = re.match(r"^-\S+\s.*?squashfs-root/(lib/modules/[^/]+/firmware/(\S+))$", line)
        if g:
            data = subprocess.run(["unsquashfs", "-cat", path, g.group(1)], capture_output=True, check=True).stdout
            yield g.group(2), data


def bt_digests(plan):
    """The digests of btqca's fw_sha256= in a bring-up plan, sorted (none if the plan has no such parameter)."""
    got = []
    with open(plan) as f:
        for line in f:
            w = line.split()
            if w[:1] == ["mod"] and len(w) > 3 and w[3].endswith("/btqca.ko"):
                for p in w[4:]:
                    if p.startswith("fw_sha256="):
                        got += p[len("fw_sha256="):].split(",")
    bad = [d for d in got if not re.fullmatch(r"[0-9a-f]{64}", d)]
    if bad:
        raise ValueError(f"{plan}: btqca fw_sha256 entries that are not sha256 digests: {bad[:2]}")
    return sorted(set(got))


def main(argv):
    plan = None
    if len(argv) == 4 and argv[2] == "--plan":
        plan = argv[3]
        argv = argv[:2]
    if len(argv) != 2:
        print(__doc__.splitlines()[2].strip(), file=sys.stderr)
        return 2
    src, out = argv
    if os.path.isdir(src):
        files = from_dir(src)
    elif tarfile.is_tarfile(src):
        files = from_tar(src)
    else:
        files = from_squashfs(src)
    rows = sorted((name, hashlib.sha256(data).hexdigest()) for name, data in files)
    if not rows:
        print(f"firmware_list: no firmware files in {src}", file=sys.stderr)
        return 1
    bad = [n for n, _ in rows if not re.fullmatch(r"[A-Za-z0-9_./-]+", n)]
    if bad:
        print(f"firmware_list: names the app cannot take: {bad[:3]}", file=sys.stderr)
        return 1
    try:
        bt = bt_digests(plan) if plan else []
    except (OSError, ValueError) as e:
        print(f"firmware_list: {e}", file=sys.stderr)
        return 1
    with open(out, "w") as f:
        f.write("oqvr-firmware 1\n" + "".join(f"fw {n} {h}\n" for n, h in rows) + "".join(f"bt {d}\n" for d in bt))
    print(f"firmware_list: {len(rows)} files" + (f", {len(bt)} Bluetooth digests" if plan else "") + f" -> {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
