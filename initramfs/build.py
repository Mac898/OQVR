#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Pack stage 1 of the mainline init (init.sh) and a static ARM64 BusyBox into a reproducible gzip newc initramfs.

    python3 -I initramfs/build.py --busybox PATH [--busybox-sha256 HEX] --parts PATH --bringup-plan PLAN
        --boot-modules DIR|TARBALL [--output PATH]

All inputs are explicit. BusyBox must be a static little-endian ARM64 ELF (BusyBox 1.36.1 with
busybox.config.fragment); the optional sha256 flag pins it, and the sha256 of every input is printed either way.
Same inputs give the same bytes: fixed inode numbers, uid/gid 0, mtime 0, gzip mtime 0.

Applet links are made here, not at boot: one `bin/<applet> -> busybox` symlink for every name in
busybox-applets.txt except STRIPPED. Stage 1 has no shell for anyone: the archive is the trust chain and the way
back only, and everything it runs is listed here.

In the archive: /init, /bin/busybox and its links, the stage-1 programs /bin/oqvr-init-service (the status LED, the
kernel log follower and the monitor while stage 1 runs), /bin/oqvr-init-return (the warm return) and
/bin/oqvr-init-bringup (SCRIPTS), /bin/oqvr-parts (parts/: reads Android's partitions), the libraries they source in /lib/oqvr (LIBS: the parts stage 2's own programs in the
root image share with them), /etc/klog-patterns (the kernel-log line classes the monitor counts and the host tools judge by), the bring-up's plan
as /etc/oqvr/bringup.plan and the .ko files its display and ufs groups load (/lib/oqvr-boot/<path>, from a directory:
DIR/<path> for each such `mod` line, or from the modules tarball: lib/modules/<release>/<path>; each file's sha256
must equal its pin in the plan), the mount points stage 1 uses (/run, /newroot) and the device nodes console, kmsg
and null. No firmware, no other program. The plan: bringup.plan in this directory pinned to the build by
plan_repin.py.

Nothing in the archive names a root image: stage 1 checks the image against the launching app's manifest, so a new
root image needs no new initramfs. A plan with a `pin root` line is refused (stage 1 no longer reads one).
"""
import argparse
import gzip
import hashlib
import stat
import struct
import sys
import tarfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
DEFAULT_OUTPUT = HERE / "out" / "initramfs.cpio.gz"
MAX_SIZE = 0x200000  # payload staging layout of the boot vehicle: initrd at 0x93000000, <= 2 MiB
APPLETS = HERE / "busybox-applets.txt"
# Shell programs next to init.sh, installed as /bin/<name> (0755): stage 1's services, the return, the bring-up.
SCRIPTS = ("oqvr-init-service", "oqvr-init-return", "oqvr-init-bringup")
# The shell libraries they source, lib/<name> here, installed as /lib/oqvr/<name> (0644). Stage 2's programs source
# the same files from the root image (/usr/lib/oqvr).
LIBS = ("bringup.sh", "service.sh", "return.sh")
KLOG_PATTERNS = HERE / "klog-patterns"   # /etc/klog-patterns: one set for the monitor and the host tools
# The bring-up's boot set: the plan groups whose modules come from the initramfs (the rest from the root image).
BOOT_GROUPS = ("display", "ufs")
# Applets with no link in the initramfs: power state (PMIC PS_HOLD / shutdown), raw block and
# flash writers, /dev/mem, the userspace watchdog daemon (it would keep pinging and defeat the
# init's watchdog petting), RTC writers and suspend, I2C writers, and modprobe: with it gone, the
# kernel's request_module() (CONFIG_MODPROBE_PATH /sbin/modprobe) finds nothing, so no module
# ever autoloads. insmod is linked for the bring-up's plan loads.
STRIPPED = frozenset("""
    reboot poweroff halt
    dd devmem shred
    mkfs.ext2 mke2fs mkfs.vfat mkdosfs mkfs.minix mkswap fdisk fdformat blkdiscard hdparm
    swapon fstrim fsfreeze freeramdisk nandwrite ubiattach ubidetach ubimkvol ubirmvol ubirsvol
    ubiupdatevol ubirename
    watchdog hwclock rtcwake i2cset i2ctransfer
    modprobe
""".split())


def archive(entries):
    data = bytearray()
    for ino, (name, mode, contents, major, minor) in enumerate(entries, 1):
        name = name.encode() + b"\0"
        fields = (ino, mode, 0, 0, 1, 0, len(contents), 0, 0, major, minor, len(name), 0)
        data += b"070701" + "".join(f"{x:08x}" for x in fields).encode() + name
        data += b"\0" * (-len(data) % 4)
        data += contents
        data += b"\0" * (-len(data) % 4)
    data += b"\0" * (-len(data) % 512)
    return bytes(data)


def read_input(path, want=None, what="input", hint=""):
    """File bytes; want = optional pinned sha256; hint = what to do if the file is missing."""
    if not path.is_file():
        raise SystemExit(f"{path}: {what} not found{hint}")
    b = path.read_bytes()
    digest = hashlib.sha256(b).hexdigest()
    if want is not None and digest != want.lower():
        raise SystemExit(f"{path}: sha256 {digest} != pinned {want}")
    print(f"  {what}: {path} sha256 {digest}", file=sys.stderr)
    return b


def check_static_arm64(path, b):
    if b[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<H", b, 18)[0] != 183:
        raise SystemExit(f"{path}: not a little-endian ARM64 ELF")
    off = struct.unpack_from("<Q", b, 32)[0]
    size, count = struct.unpack_from("<HH", b, 54)
    if any(struct.unpack_from("<I", b, off + i * size)[0] == 3 for i in range(count)):
        raise SystemExit(f"{path}: must be statically linked")
    return b


def check_plan(plan, plan_path):
    """Refuse a plan that pins a root image: the launching app's manifest is the one root check."""
    if any(l.split()[:2] == ["pin", "root"] for l in plan.decode().splitlines()):
        raise SystemExit(f"{plan_path}: a `pin root` line; stage 1 checks the root image against the launching "
                         "app's manifest only")


def boot_module_reader(src, plan):
    """A function path -> bytes for the boot set: from a directory or from a modules tarball."""
    if src.is_dir():
        return lambda path: read_input(src / path, None, f"boot module {path}")
    rel = next((l.split()[1] for l in plan.decode().splitlines() if l.startswith("release ")), None)
    if rel is None:
        raise SystemExit("the plan has no release line")
    members = {}
    with tarfile.open(src, "r:*") as t:
        for m in t:
            name = m.name[2:] if m.name.startswith("./") else m.name
            pre = f"lib/modules/{rel}/"
            if m.isreg() and name.startswith(pre) and name.endswith(".ko"):
                members[name[len(pre):]] = t.extractfile(m).read()

    def read(path):
        if path not in members:
            raise SystemExit(f"{src}: no lib/modules/{rel}/{path}")
        return members[path]
    return read


def bringup_entries(plan, plan_path, boot_src):
    """The plan as etc/oqvr/bringup.plan and, with boot_src, the boot set's .ko files as lib/oqvr-boot/<path>, each
    checked against its plan pin."""
    out = [("etc/oqvr", stat.S_IFDIR | 0o755, b"", 0, 0), ("etc/oqvr/bringup.plan", stat.S_IFREG | 0o644, plan, 0, 0)]
    if boot_src is None:
        return out
    read = boot_module_reader(boot_src, plan)
    dirs, files = [], []
    for line in plan.decode().splitlines():
        w = line.split()
        if len(w) < 5 or w[0] != "mod" or w[1] not in BOOT_GROUPS:
            continue
        path, pin = w[3], next((x[7:] for x in w if x.startswith("sha256:")), None)
        if not path.startswith("kernel/") or ".." in path.split("/") or not pin:
            raise SystemExit(f"{plan_path}: bad module line {line[:80]!r}")
        if any(f[0] == f"lib/oqvr-boot/{path}" for f in files):
            continue
        data = read(path)
        got = hashlib.sha256(data).hexdigest()
        if got != pin:
            raise SystemExit(f"boot module {path}: sha256 {got} is not its plan pin {pin}")
        parts = f"lib/oqvr-boot/{path}".split("/")
        for i in range(1, len(parts)):
            d = "/".join(parts[:i])
            if d not in dirs:
                dirs.append(d)
        files.append((f"lib/oqvr-boot/{path}", stat.S_IFREG | 0o644, data, 0, 0))
    if not files:
        raise SystemExit(f"{plan_path}: no {'/'.join(BOOT_GROUPS)} module lines for --boot-modules")
    return out + [(d, stat.S_IFDIR | 0o755, b"", 0, 0) for d in dirs if d != "lib"] + files


def applet_links():
    """Sorted applet names to link: busybox-applets.txt minus STRIPPED."""
    names = APPLETS.read_text().split()
    bad = [n for n in names if not all(c.isalnum() or c in "_.[-" for c in n)]
    if bad or len(set(names)) != len(names):
        raise SystemExit(f"{APPLETS}: bad or duplicate applet names {bad[:3]}")
    unknown = sorted(STRIPPED - set(names))
    if unknown:
        raise SystemExit(f"STRIPPED names that are not applets: {unknown}")
    return sorted(set(names) - STRIPPED)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--busybox", type=Path, required=True, help="static aarch64 BusyBox")
    ap.add_argument("--busybox-sha256", help="refuse unless the BusyBox has this sha256")
    ap.add_argument("--parts", type=Path, required=True, help="static aarch64 oqvr-parts (parts/build.sh)")
    ap.add_argument("--bringup-plan", type=Path, required=True,
                    help="the bring-up plan (bringup.plan here, after plan_repin.py) as /etc/oqvr/bringup.plan")
    ap.add_argument("--boot-modules", type=Path, required=True,
                    help="the plan's display and ufs .ko files: a directory (kernel/... paths) or the modules tarball")
    ap.add_argument("--init", type=Path, default=HERE / "init.sh")
    ap.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    a = ap.parse_args()

    init = a.init.read_bytes()
    if not init.startswith(b"#!/bin/busybox sh\n"):
        raise SystemExit(f"{a.init}: must start with #!/bin/busybox sh")
    busybox = check_static_arm64(a.busybox, read_input(a.busybox, a.busybox_sha256, "busybox"))
    dirs = ["bin", "dev", "dev/pts", "proc", "sys", "config", "etc", "lib", "lib/oqvr", "run", "tmp", "newroot"]
    entries = [(d, stat.S_IFDIR | 0o755, b"", 0, 0) for d in dirs]
    entries += [("bin/busybox", stat.S_IFREG | 0o755, busybox, 0, 0)]
    entries += [(f"bin/{n}", stat.S_IFLNK | 0o777, b"busybox", 0, 0) for n in applet_links()]
    clash = sorted(set(SCRIPTS) & set(applet_links()))
    if clash:
        raise SystemExit(f"scripts named like applets: {clash}")
    for n in SCRIPTS:
        body = (HERE / n).read_bytes()
        if not body.startswith(b"#!/bin/sh\n"):
            raise SystemExit(f"{HERE / n}: must start with #!/bin/sh")
        entries += [(f"bin/{n}", stat.S_IFREG | 0o755, body, 0, 0)]
    parts = check_static_arm64(a.parts, read_input(a.parts, None, "oqvr-parts"))
    entries += [("bin/oqvr-parts", stat.S_IFREG | 0o755, parts, 0, 0)]
    for n in LIBS:
        body = (HERE / "lib" / n).read_bytes()
        if body.startswith(b"#!") or not body.startswith(b"# SPDX-License-Identifier: "):
            raise SystemExit(f"{HERE / 'lib' / n}: a sourced library: no #! line, the licence line first")
        entries += [(f"lib/oqvr/{n}", stat.S_IFREG | 0o644, body, 0, 0)]
    plan = a.bringup_plan.read_bytes()
    check_plan(plan, a.bringup_plan)
    entries += bringup_entries(plan, a.bringup_plan, a.boot_modules)
    entries += [
        ("init", stat.S_IFREG | 0o755, init, 0, 0),
        ("dev/console", stat.S_IFCHR | 0o600, b"", 5, 1),
        ("dev/kmsg", stat.S_IFCHR | 0o600, b"", 1, 11),
        ("dev/null", stat.S_IFCHR | 0o666, b"", 1, 3),
        ("etc/klog-patterns", stat.S_IFREG | 0o644, KLOG_PATTERNS.read_bytes(), 0, 0),
        ("TRAILER!!!", 0, b"", 0, 0),
    ]
    data = gzip.compress(archive(entries), compresslevel=9, mtime=0)
    if len(data) > MAX_SIZE:
        raise SystemExit(f"initramfs is {len(data)} bytes; the staging layout allows {MAX_SIZE}")
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_bytes(data)
    digest = hashlib.sha256(data).hexdigest()
    a.output.with_name(a.output.name + ".sha256").write_text(f"{digest}  {a.output.name}\n")
    print(f"{a.output}: {len(data)} bytes, sha256 {digest}, {len(entries) - 1} entries")


if __name__ == "__main__":
    main()
