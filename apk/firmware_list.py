#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""firmware_list.py: the APK's firmware list (apk/build.sh FIRMWARE=) from the firmware files Linux loads.

    firmware_list.py SOURCE OUT

SOURCE is one of:
  - a modules tarball (kernel/build.sh's form) or a root image (rootfs.sqfs, read with unsquashfs): every regular
    file under lib/modules/<release>/firmware/
  - a directory: every regular file under it
OUT gets `oqvr-firmware 1`, then one `fw NAME SHA256` line per file, sorted by NAME (relative to the firmware
directory). The app checks the headset's own files against this list and copies only those that match.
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


def main(argv):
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
    with open(out, "w") as f:
        f.write("oqvr-firmware 1\n" + "".join(f"fw {n} {h}\n" for n, h in rows))
    print(f"firmware_list: {len(rows)} files -> {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
