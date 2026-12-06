#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""handoff_fit.py: check that an APK's block map fits the loader's handoff metadata region at any fragmentation.

    handoff_fit.py handoff-manifest.json

The loader writes into its 1 MiB metadata region a 104-byte header, then per APK file an 88-byte record and its
extents (12 bytes each), then the manifest as it is (quest-kexec module/qkx_handoff.h: QKX_HANDOFF_META_SIZE). It
refuses a map that does not fit, before the jump. The manifest itself is limited to 64 KiB. How many extents f2fs
gives a file is only known on the headset, so this checks the worst case of one extent per 4 KiB block. The Launch
may add the user's files (firmware and calibration, at most 64 MiB) as one more file: its record, extents and
manifest element are counted too.
Exit 0: fits. 1: may not fit. 2: not a handoff manifest.
"""
import json
import os
import sys

META_SIZE = 0x100000
HDR, FILE_REC, EXTENT = 104, 88, 12
BLOCK = 4096
MANIFEST_MAX = 64 * 1024
EXTRA_NAME = "qkx-user.cpio"
EXTRA_MAX = 64 << 20
EXTRA_JSON = 140              # its element in the manifest's `apks` list, at most


def fit(manifest_path):
    raw = open(manifest_path, "rb").read()
    m = json.loads(raw)
    if m.get("format") != "qkx-apk-manifest" or m.get("block_size") != BLOCK or not m.get("apks"):
        return 2, "not a qkx-apk-manifest with 4096-byte blocks"
    used = HDR + len(raw)
    blocks = 0
    for a in m["apks"]:
        n = -(-int(a["size"]) // BLOCK)
        blocks += n
        used += FILE_REC + EXTENT * n
    if not any(a.get("name") == EXTRA_NAME for a in m["apks"]):
        used += FILE_REC + EXTENT * (EXTRA_MAX // BLOCK) + EXTRA_JSON
    line = (f"handoff-fit: {len(m['apks'])} APK file(s) and the user's files, {blocks} APK blocks; worst case "
            f"{used} of {META_SIZE} bytes (manifest {len(raw)} bytes, limit {MANIFEST_MAX})")
    if len(raw) > MANIFEST_MAX:
        return 1, line + ": the manifest is over the loader's limit"
    if used > META_SIZE:
        return 1, line + ": may not fit"
    return 0, line + f": fits ({META_SIZE - used} bytes to spare)"


def main(argv):
    if len(argv) != 1 or not os.path.isfile(argv[0]):
        print(__doc__.splitlines()[2].strip(), file=sys.stderr)
        return 2
    rc, line = fit(argv[0])
    print(line)
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
