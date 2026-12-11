#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Pack the mainline init (init.sh), a static ARM64 BusyBox, a static kexec and optional Adreno
firmware into a reproducible gzip newc initramfs.

    python3 -I initramfs/build.py [--busybox PATH] [--kexec PATH]
        [--firmware-dir DIR] [--busybox-sha256 HEX] [--kexec-sha256 HEX]
        [--firmware-sha256 FILE=HEX ...] [--output PATH]

All inputs are explicit. BusyBox and kexec default to what build-static-tools.sh writes to
initramfs/out/static/ (BusyBox 1.36.1, kexec-tools 2.0.32); both must be static little-endian ARM64 ELF.
The optional sha256 flags pin them; the sha256 of every input is printed either way. Same inputs give
the same bytes: fixed inode numbers, uid/gid 0, mtime 0, gzip mtime 0.

Applet links are made here, not at boot: one `bin/<applet> -> busybox` symlink for every name in
busybox-applets.txt (the `busybox --list` of the BusyBox that build-static-tools.sh builds) except
STRIPPED. The shell has no standalone applet lookup, so a stripped name is "not found" from the telnet
shell. That is a speed bump (`/bin/busybox reboot` still works); tools/dev's denylist is the real guard.
The init never runs reboot: the return to Android goes through /proc/oqvr_boot_warm_reset or a watchdog bite.

Also in the archive: /bin/oqvr-client, /bin/oqvr-report, /bin/oqvr-status, /bin/oqvr-bringup, /bin/oqvr-sleep,
/bin/oqvr-sleepkey and /bin/oqvr-ctrlcal (SCRIPTS: shell programs from this directory), with --sleepd PATH the power key's sleep daemon
/bin/oqvr-sleepd (static ARM64, from build-oqvr-sleepd.sh; without it the archive has no daemon and oqvr-sleepkey says so), with
--menud PATH the in-headset menus' backend /bin/oqvr-menud (static ARM64, from build-oqvr-menud.sh; oqvr-bringup starts
it only when the plan has `start menud`), /etc/klog-patterns (the kernel-log line classes the init counts and the host tools
judge by: klog-patterns in this directory), /sbin/kexec (run only by `tools/dev kexec-self`), insmod/rmmod links (modprobe stays
stripped, so nothing autoloads), and, with --firmware-dir, Adreno 650 firmware at the /lib/firmware paths
the kernel requests: a650_sqe.fw and a650_gmu.bin (linux-firmware or your own device) and a650_zap.elf
(signed for the device, so it has to come from your own headset). It is read from RAM at the first
render-node open after the GPU modules load. Without --firmware-dir no firmware is added, and no other
firmware ever is. An archive built with firmware must not be redistributed.

With --bringup-plan PLAN the archive carries the bring-up's plan as /etc/oqvr/bringup.plan (the init then runs
oqvr-bringup when no host drives the boot), and with --boot-modules the .ko files the plan's display and ufs
groups load first, as /lib/oqvr-boot/<path>: from a directory (DIR/<path> for each such `mod` line) or from the
modules tarball (lib/modules/<release>/<path>); each file's sha256 must equal its pin in the plan. bringup.plan in
this directory is the release's plan. --root-sha HEX adds `pin root HEX` after the plan's other pins: the bring-up
then mounts only the root image with that sha256. Without a plan the init never starts the bring-up.
"""
import argparse
import gzip
import hashlib
import re
import stat
import struct
import sys
import tarfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
BUILD_HINT = " (build it with initramfs/build-static-tools.sh, or pass --busybox/--kexec)"
STATIC_DIR = HERE / "out" / "static"
DEFAULT_BUSYBOX = STATIC_DIR / "busybox"
DEFAULT_KEXEC = STATIC_DIR / "kexec"
# (path in the archive, source file name in --firmware-dir)
FIRMWARE = (
    ("lib/firmware/qcom/a650_sqe.fw", "a650_sqe.fw"),
    ("lib/firmware/qcom/a650_gmu.bin", "a650_gmu.bin"),
    ("lib/firmware/qcom/sm8250/oculus/hollywood/a650_zap.mbn", "a650_zap.elf"),
)
DEFAULT_OUTPUT = HERE / "out" / "initramfs.cpio.gz"
MAX_SIZE = 0x200000  # payload staging layout of the boot vehicle: initrd at 0x93000000, <= 2 MiB
APPLETS = HERE / "busybox-applets.txt"
# Shell programs next to init.sh, installed as /bin/<name> (0755): the client supervisor, the status and the
# report for a shell (docs/initramfs.md).
SCRIPTS = ("oqvr-client", "oqvr-report", "oqvr-status", "oqvr-bringup", "oqvr-sleep", "oqvr-sleepkey", "oqvr-ctrlcal")
BINARIES = ("oqvr-sleepd", "oqvr-menud")   # static programs from --sleepd and --menud (bin/<name>)
KLOG_PATTERNS = HERE / "klog-patterns"   # /etc/klog-patterns: one set for the init and the host tools
# The bring-up's boot set: the plan groups whose modules come from the initramfs (the rest from the root image).
BOOT_GROUPS = ("display", "ufs")
# The bring-up's optics stage: the optics file maker and the lens profile, from userspace/monado.
OPTICS_DIR = HERE.parent / "userspace" / "monado"
OPTICS_FILES = ("make_optics.py", "lens-profile.json")
# Applets with no link in the initramfs: power state (PMIC PS_HOLD / shutdown), raw block and
# flash writers, /dev/mem, the userspace watchdog daemon (it would keep pinging and defeat the
# init's reset paths), RTC writers and suspend, I2C writers, and modprobe: with it gone, the
# kernel's request_module() (CONFIG_MODPROBE_PATH /sbin/modprobe) finds nothing, so no module
# ever autoloads. insmod and rmmod are linked (fixed `tools/dev mod-load`/`mod-unload` commands
# with an allowlist file; the denylist still refuses them in free-form commands).
STRIPPED = frozenset("""
    reboot poweroff halt
    dd devmem shred
    mkfs.ext2 mke2fs mkfs.vfat mkdosfs mkfs.minix mkswap fdisk fdformat blkdiscard hdparm
    fsfreeze freeramdisk nandwrite ubiattach ubidetach ubimkvol ubirmvol ubirsvol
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


def firmware_pins(items):
    """{source file name: sha256} from --firmware-sha256 FILE=HEX arguments."""
    names = {src for _, src in FIRMWARE}
    pins = {}
    for item in items or []:
        name, _, sha = item.partition("=")
        if name not in names or len(sha) != 64 or name in pins:
            raise SystemExit(f"--firmware-sha256 {item!r}: want FILE=HEX once per file, FILE one of {sorted(names)}")
        pins[name] = sha
    return pins


def firmware_entries(fwdir, pins=None):
    """Directory entries (parents first) and 0644 file entries for the FIRMWARE files found in fwdir."""
    present = [(dest, src) for dest, src in FIRMWARE if (fwdir / src).is_file()]
    missing = [src for src in (pins or {}) if not (fwdir / src).is_file()]
    if missing:
        raise SystemExit(f"{fwdir}: pinned firmware {missing} not found")
    if not present:
        raise SystemExit(f"{fwdir}: none of {', '.join(src for _, src in FIRMWARE)} found")
    for dest, src in FIRMWARE:
        if (dest, src) not in present:
            print(f"warning: {fwdir / src} not found; the GPU will not probe without it", file=sys.stderr)
    dirs, files = [], []
    for dest, src in present:
        parts = dest.split("/")
        for i in range(1, len(parts)):
            d = "/".join(parts[:i])
            if d not in dirs:
                dirs.append(d)
        files.append((dest, stat.S_IFREG | 0o644, read_input(fwdir / src, (pins or {}).get(src), what=f"firmware {src}"), 0, 0))
    return [(d, stat.S_IFDIR | 0o755, b"", 0, 0) for d in dirs] + files


def plan_with_root(plan, root_sha):
    """The plan with `pin root ROOT_SHA` after its last pin line."""
    if not re.fullmatch(r"[0-9a-f]{64}", root_sha):
        raise SystemExit("--root-sha: 64 lowercase hex digits")
    lines = plan.decode().splitlines(keepends=True)
    if any(l.startswith("pin root ") for l in lines):
        raise SystemExit("--root-sha: the plan already pins a root image")
    at = max((i for i, l in enumerate(lines) if l.startswith(("pin ", "release "))), default=None)
    if at is None:
        raise SystemExit("--root-sha: the plan has no release line")
    lines.insert(at + 1, f"pin root {root_sha}\n")
    return "".join(lines).encode()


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
    # The optics stage's tool: make_optics.py and its lens profile (lib/oqvr-optics), run in the image's chroot.
    optics = [("lib/oqvr-optics", stat.S_IFDIR | 0o755, b"", 0, 0)] + [
        (f"lib/oqvr-optics/{n}", stat.S_IFREG | 0o644, (OPTICS_DIR / n).read_bytes(), 0, 0) for n in OPTICS_FILES]
    return out + [(d, stat.S_IFDIR | 0o755, b"", 0, 0) for d in dirs if d != "lib"] + files + optics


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
    ap.add_argument("--busybox", type=Path, default=DEFAULT_BUSYBOX,
                    help="static aarch64 BusyBox (default: %(default)s, from build-static-tools.sh)")
    ap.add_argument("--kexec", type=Path, default=DEFAULT_KEXEC,
                    help="static aarch64 kexec (default: %(default)s, from build-static-tools.sh)")
    ap.add_argument("--firmware-dir", type=Path, default=None,
                    help="optional directory with a650_sqe.fw, a650_gmu.bin, a650_zap.elf (default: none, no firmware)")
    ap.add_argument("--busybox-sha256", help="refuse unless the BusyBox has this sha256")
    ap.add_argument("--kexec-sha256", help="refuse unless the kexec has this sha256")
    ap.add_argument("--firmware-sha256", action="append", metavar="FILE=HEX",
                    help="refuse unless firmware FILE (a source name in --firmware-dir) has this sha256; repeatable")
    ap.add_argument("--bringup-plan", type=Path, default=None,
                    help="the bring-up plan (the release's: bringup.plan here) as /etc/oqvr/bringup.plan "
                         "(default: none, no bring-up)")
    ap.add_argument("--root-sha", help="with --bringup-plan: add `pin root HEX`, the root image's sha256")
    ap.add_argument("--boot-modules", type=Path, default=None,
                    help="the plan's display and ufs .ko files: a directory (kernel/... paths) or the modules tarball")
    ap.add_argument("--sleepd", type=Path, default=None,
                    help="static aarch64 oqvr-sleepd (build-oqvr-sleepd.sh) as /bin/oqvr-sleepd (default: none)")
    ap.add_argument("--sleepd-sha256", help="refuse unless the oqvr-sleepd has this sha256")
    ap.add_argument("--menud", type=Path, default=None,
                    help="static aarch64 oqvr-menud (build-oqvr-menud.sh) as /bin/oqvr-menud (default: none)")
    ap.add_argument("--menud-sha256", help="refuse unless the oqvr-menud has this sha256")
    ap.add_argument("--init", type=Path, default=HERE / "init.sh")
    ap.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    a = ap.parse_args()

    init = a.init.read_bytes()
    if not init.startswith(b"#!/bin/busybox sh\n"):
        raise SystemExit(f"{a.init}: must start with #!/bin/busybox sh")
    busybox = check_static_arm64(a.busybox, read_input(a.busybox, a.busybox_sha256, "busybox", BUILD_HINT))
    kexec = check_static_arm64(a.kexec, read_input(a.kexec, a.kexec_sha256, "kexec", BUILD_HINT))
    dirs = ["bin", "sbin", "dev", "dev/pts", "proc", "sys", "config", "etc", "root", "tmp"]
    entries = [(d, stat.S_IFDIR | 0o755, b"", 0, 0) for d in dirs]
    entries += [("bin/busybox", stat.S_IFREG | 0o755, busybox, 0, 0)]
    entries += [(f"bin/{n}", stat.S_IFLNK | 0o777, b"busybox", 0, 0) for n in applet_links()]
    entries += [("sbin/kexec", stat.S_IFREG | 0o755, kexec, 0, 0)]
    clash = sorted((set(SCRIPTS) | set(BINARIES)) & set(applet_links()))
    if clash:
        raise SystemExit(f"scripts named like applets: {clash}")
    for n in SCRIPTS:
        body = (HERE / n).read_bytes()
        if not body.startswith(b"#!/bin/sh\n"):
            raise SystemExit(f"{HERE / n}: must start with #!/bin/sh")
        entries += [(f"bin/{n}", stat.S_IFREG | 0o755, body, 0, 0)]
    if a.sleepd is not None:
        sleepd = check_static_arm64(a.sleepd, read_input(a.sleepd, a.sleepd_sha256, "oqvr-sleepd"))
        entries += [("bin/oqvr-sleepd", stat.S_IFREG | 0o755, sleepd, 0, 0)]
    elif a.sleepd_sha256:
        raise SystemExit("--sleepd-sha256 needs --sleepd")
    if a.menud is not None:
        menud = check_static_arm64(a.menud, read_input(a.menud, a.menud_sha256, "oqvr-menud"))
        entries += [("bin/oqvr-menud", stat.S_IFREG | 0o755, menud, 0, 0)]
    elif a.menud_sha256:
        raise SystemExit("--menud-sha256 needs --menud")
    if a.firmware_dir is not None:
        entries += firmware_entries(a.firmware_dir, firmware_pins(a.firmware_sha256))
    elif a.firmware_sha256:
        raise SystemExit("--firmware-sha256 needs --firmware-dir")
    if a.bringup_plan is not None:
        if a.boot_modules is not None and a.firmware_dir is None:
            entries += [("lib", stat.S_IFDIR | 0o755, b"", 0, 0)]
        plan = a.bringup_plan.read_bytes()
        if a.root_sha:
            plan = plan_with_root(plan, a.root_sha)
        entries += bringup_entries(plan, a.bringup_plan, a.boot_modules)
    elif a.boot_modules is not None or a.root_sha:
        raise SystemExit("--boot-modules and --root-sha need --bringup-plan")
    entries += [
        ("init", stat.S_IFREG | 0o755, init, 0, 0),
        ("dev/console", stat.S_IFCHR | 0o600, b"", 5, 1),
        ("dev/kmsg", stat.S_IFCHR | 0o600, b"", 1, 11),
        ("dev/null", stat.S_IFCHR | 0o666, b"", 1, 3),
        # Root is locked: no password login until oqvr-bringup installs the hash the user set.
        ("etc/passwd", stat.S_IFREG | 0o644, b"root:x:0:0:root:/root:/bin/sh\n", 0, 0),
        ("etc/shadow", stat.S_IFREG | 0o600, b"root:*::0:::::\n", 0, 0),
        ("etc/group", stat.S_IFREG | 0o644, b"root:x:0:\n", 0, 0),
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
