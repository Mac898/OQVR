#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make the starter's boot image from the headset's own boot image. Host only; writes one file.

  starter-image.py BOOT_IMG --starter starter --busybox busybox --loaders DIR --out FILE
                   [--mode probe | hand | auto] [--misc PLACE] [--system PLACE]... [--max MIB]

BOOT_IMG is the `boot` (or `recovery`) partition of your headset, or that file of the same Quest OS version. Its kernel,
device trees, addresses and command line stay as they are; only the ramdisk is replaced, by the starter (../starter).
The result holds Meta's kernel: it is for your own headset, never to be passed on. With --mode auto it also keeps Android's recovery,
if BOOT_IMG is `recovery`: the starter hands Android's own requests to it.

  --starter   starter/build.sh's program
  --busybox   a static arm64 BusyBox, for the shell
  --loaders   the loader build (loader/build.sh, or a release's): loaders.json and the modules. Only those built for this
              kernel's release go in
  --mode      probe: a USB shell and a report, no start of Linux (the default). hand: `starter jump` works in the shell.
              auto: Linux by itself; needs --misc and --system
  --misc, --system   PARTLABEL=name or a path in the ramdisk's RAM
  --max       the partition's size in MiB: 80 for boot (the default), 64 for recovery

Refused: anything but boot image header 2, a kernel that is not a plain arm64 Image or that lacks what the starter needs,
a kernel no loader is built for.
"""
import argparse
import gzip
import hashlib
import importlib.util
import json
import os
import re
import stat
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
PUBLIC = os.path.dirname(HERE)
HEADER = struct.Struct("<8s10I16s512s32s1024sIQIIQ")    # the boot image header, version 2
HEADER_LEN = 1660
BANNER = re.compile(rb"Linux version ([0-9][!-~]*) \(")
PLACE = re.compile(r"PARTLABEL=[A-Za-z0-9_-]{1,36}|/[A-Za-z0-9/_.-]{1,60}")
# the kernel's own configuration, where it carries one
NEEDS = {"CONFIG_BLK_DEV_INITRD": "y", "CONFIG_RD_GZIP": "y", "CONFIG_CONFIGFS_FS": "y", "CONFIG_USB_CONFIGFS_ECM": "y",
         "CONFIG_MODULES": "y", "CONFIG_TMPFS": "y", "CONFIG_UNIX98_PTYS": "y", "CONFIG_PRINTK": "y"}


class Refused(Exception):
    pass


def initramfs_tools():
    spec = importlib.util.spec_from_file_location("initramfs_build", os.path.join(PUBLIC, "initramfs", "build.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def read(path):
    with open(path, "rb") as f:
        return f.read()


# ---- the boot image -------------------------------------------------------------------------------------------------
def pages(n, page):
    return -(-n // page) * page


def unpack(raw):
    """(header fields, [kernel, ramdisk, second, recovery_dtbo, dtb])"""
    if raw[:8] != b"ANDROID!" or len(raw) < HEADER_LEN:
        raise Refused("not an Android boot image")
    version = struct.unpack_from("<I", raw, 40)[0]
    if version != 2:
        raise Refused(f"boot image header version {version}, not 2")
    h = list(HEADER.unpack_from(raw))
    page = h[8]
    if page != 4096 or h[17] != HEADER_LEN:
        raise Refused(f"page size {page} and header size {h[17]}, not 4096 and {HEADER_LEN}")
    at, parts = page, []
    for size in (h[1], h[3], h[5], h[15], h[18]):
        if at + size > len(raw):
            raise Refused(f"cut short: a part ends at {at + size}, the file at {len(raw)}")
        parts.append(raw[at:at + size])
        at += pages(size, page)
    if h[15] and h[16] != page + sum(pages(len(p), page) for p in parts[:3]):
        raise Refused(f"its overlay table is said to be at {h[16]}, not behind the ramdisk")
    return h, parts


def pack(h, parts):
    page, digest = h[8], hashlib.sha1()
    for p in parts:
        digest.update(p + struct.pack("<I", len(p)))
    h = list(h)
    h[1], h[3], h[5], h[15], h[18] = (len(p) for p in parts)
    h[13] = digest.digest().ljust(32, b"\0")
    h[16] = page + sum(pages(len(p), page) for p in parts[:3]) if parts[3] else 0
    out = HEADER.pack(*h).ljust(page, b"\0")
    return out + b"".join(p.ljust(pages(len(p), page), b"\0") for p in parts)


def kernel_release(kernel):
    if kernel[56:60] != b"ARM\x64":
        raise Refused("its kernel is not an uncompressed arm64 Image")
    found = set(BANNER.findall(kernel))
    if len(found) != 1:
        raise Refused(f"its kernel names {len(found)} releases, not one")
    at = kernel.find(b"IKCFG_ST")
    if at >= 0:
        conf = zlib.decompressobj(31).decompress(kernel[at + 8:]).decode()
        have = dict(l.split("=", 1) for l in conf.splitlines() if l.startswith("CONFIG_"))
        lacks = [k for k, v in NEEDS.items() if have.get(k) != v]
        if lacks or have.get("CONFIG_MODULE_SIG_FORCE") == "y":
            raise Refused(f"its kernel cannot run the starter: {', '.join(lacks) or 'it takes signed modules only'}")
    return found.pop().decode()


# ---- the ramdisk ----------------------------------------------------------------------------------------------------
def loaders(folder, release):
    """[(group, loader, ion_secmap)] for the kernel's release, newest first."""
    out = []
    for g in json.loads(read(os.path.join(folder, "loaders.json")))["groups"]:
        if not any(release.startswith(r) for r in g["known_releases"]):
            continue
        files = []
        for what, e in (("loader", g["loader"]), ("ion_secmap", g["helpers"]["ion_secmap"])):
            b = read(os.path.join(folder, e["asset"]))
            if hashlib.sha256(b).hexdigest() != e["sha256"]:
                raise Refused(f"{e['asset']} is not the file loaders.json names")
            files.append(b)
        if b"parmtype=selfcheck_only:bool\0" not in files[0]:
            raise Refused(f"the loader {g['group']} has no self-check")
        out.append((g["group"], *files))
    if not out:
        raise Refused(f"no loader in {folder} is built for kernel {release}")
    return out[::-1]


def app_values():
    """What the app's launch uses, from its own files: the panels' table and the loader's parameters."""
    m = re.search(r'^PANELS="([^"]*)"', read(os.path.join(PUBLIC, "apk", "launch.sh")).decode(), re.M)
    panels = m[1].splitlines() if m else []
    if not panels or any(not re.fullmatch(r"\S+ oculus,hollywood-\S+", l) for l in panels):
        raise Refused("apk/launch.sh has no table of panels")
    params = read(os.path.join(PUBLIC, "apk", "loader-params.txt")).decode().split()
    if params.count("execute=1") != 1:
        raise Refused("apk/loader-params.txt lacks execute=1")
    return "\n".join(panels) + "\n", " ".join(params) + "\n"


def android_recovery(old):
    """The old ramdisk, unpacked, if it is Android's recovery; None if it is another."""
    if old[:2] != b"\x1f\x8b":
        raise Refused("its ramdisk is not a gzip one")
    d = zlib.decompressobj(31)
    data = d.decompress(old, 512 << 20)
    if d.unconsumed_tail or not d.eof or d.unused_data.strip(b"\0"):
        raise Refused("its ramdisk is larger than 512 MiB, cut short, or more than one")
    return data if re.search(rb"070701[0-9A-Fa-f]{104}(\./|/)?system/bin/recovery\0", data) else None


def ramdisk(a, release, recovery):
    tools = initramfs_tools()
    exe = {n: tools.check_static_arm64(p, read(p)) for n, p in (("starter", a.starter), ("busybox", a.busybox))}
    panels, params = app_values()
    conf = f"mode {a.mode}\n" + (f"misc {a.misc}\n" if a.misc else "") + "".join(f"system {s}\n" for s in a.system)
    entries = [(d, stat.S_IFDIR | 0o755, b"", 0, 0) for d in ("bin", "etc", "lib", "lib/starter", "lib/starter/loaders")]
    entries += [("init", stat.S_IFREG | 0o755, exe["starter"], 0, 0),
                ("bin/starter", stat.S_IFLNK | 0o777, b"../init", 0, 0),
                ("bin/busybox", stat.S_IFREG | 0o755, exe["busybox"], 0, 0)]
    entries += [(f"bin/{n}", stat.S_IFLNK | 0o777, b"busybox", 0, 0)
                for n in tools.applet_links() if n not in ("mknod", "insmod", "rmmod")]
    entries += [(n, stat.S_IFREG | 0o644, t.encode(), 0, 0) for n, t in (
        ("etc/starter.conf", conf), ("lib/starter/panels", panels), ("lib/starter/loader-params.txt", params))]
    if recovery:
        entries.append(("lib/starter/recovery.cpio", stat.S_IFREG | 0o600, recovery, 0, 0))
    names = []
    for i, (group, ko, sec) in enumerate(loaders(a.loaders, release)):
        d = f"lib/starter/loaders/{i}-{group}"
        names.append(group)
        entries += [(d, stat.S_IFDIR | 0o755, b"", 0, 0), (f"{d}/quest_kexec.ko", stat.S_IFREG | 0o644, ko, 0, 0),
                    (f"{d}/ion_secmap.ko", stat.S_IFREG | 0o644, sec, 0, 0)]
    entries.append(("TRAILER!!!", 0, b"", 0, 0))
    return gzip.compress(tools.archive(entries), 9, mtime=0), names


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("boot_img")
    for n in ("starter", "busybox", "loaders", "out"):
        ap.add_argument("--" + n, required=True)
    ap.add_argument("--mode", choices=("probe", "hand", "auto"), default="probe")
    ap.add_argument("--misc", default="")
    ap.add_argument("--system", action="append", default=[])
    ap.add_argument("--max", type=int, default=80)
    a = ap.parse_args()
    try:
        if len(a.system) > 2 or any(not PLACE.fullmatch(p) for p in a.system + [a.misc] * bool(a.misc)):
            raise Refused("a place is PARTLABEL=name or a path; two systems at most")
        if a.mode == "auto" and not (a.misc and a.system):
            raise Refused("--mode auto needs --misc and --system")
        h, parts = unpack(read(a.boot_img))
        release = kernel_release(parts[0])
        recovery = android_recovery(parts[1]) if a.mode == "auto" else None
        parts[1], groups = ramdisk(a, release, recovery)
        img = pack(h, parts)
        if len(img) > a.max << 20:
            raise Refused(f"the image has {len(img)} bytes, the partition {a.max << 20}")
        unpack(img)
        with open(a.out + ".part", "wb") as f:
            f.write(img)
        os.replace(a.out + ".part", a.out)
    except (Refused, OSError, KeyError, ValueError, zlib.error, struct.error) as e:
        print(f"starter-image: {e if isinstance(e, (Refused, OSError)) else f'malformed: {e!r}'}", file=sys.stderr)
        return 1
    print(f"{a.out}: mode {a.mode}, kernel {release}, loaders {' '.join(groups)}, ramdisk {len(parts[1])} bytes, " +
          ("with Android's recovery, " if recovery else "") + f"{len(img)} in all, sha256 {hashlib.sha256(img).hexdigest()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
