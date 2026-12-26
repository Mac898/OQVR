#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""boot.py: the Launch's boot directory (apk/build.sh BOOT=) from a kernel build, an initramfs and the loader tools.

    apk/boot.py --out DIR [--quest-kexec QK] --kernel Image --initramfs initramfs.cpio.gz --dtb kernel.dtb
                --iomem iomem.txt [--cmdline-file apk/cmdline.txt | --cmdline TEXT] [--modules modules.tar.gz]
                [--loader-params apk/loader-params.txt] [--slot 32768] [--console-login]
                [--loader quest_kexec.ko --helpers DIR]

QK holds tools/prepare.py and tools/handoff-dtb.sh: by default this repository's loader/ (from quest-kexec,
https://github.com/Mac898/quest-kexec). --dtb is the kernel build's sm8250-oculus-hollywood.dtb; --iomem is /proc/iomem as Android
shows it on the headset (`adb shell su -c 'cat /proc/iomem' > iomem.txt`), which prepare.py places the kernel by.

The command line names no kernel release: each @KERNEL_RELEASE@ in it becomes the release of the kernel it boots,
read from the Image's banner (`Linux version <release> (`, the release starting with a digit). --modules (the kernel
build's modules tarball, lib/modules/<release>/...) must hold that same release. A firmware_class.path word under
/lib/modules/ that names another release is refused: a command line written for another kernel never reaches the
boot files.

Writes into DIR (replaced if it exists):
  payload/            prepare.py's output for these inputs, the command line and --keep-watchdog
  kernel.img          payload/Image
  initramfs.img       payload/initramfs
  boot.dtb            payload/boot.dtb (bootargs: the command line, its release filled in), then handoff-dtb.sh (the userspace handoff's two no-map reservations), then
                      /chosen linux,initrd-end moved past the initramfs by --slot bytes: the Launch appends the
                      user's settings there. --console-login adds oqvr_boot_console=login to /chosen bootargs (the
                      USB console then asks for root's password)
  loader-params.txt   the loader's module parameters, one line
  quest_kexec.ko, ion_secmap.ko, marker_read.ko   with --loader: one loader and its helpers (HELPERS/ion_secmap.ko,
                      HELPERS/marker_read.ko). Without it the loaders come from build.sh's LOADER_BUILD_MAP
  BOOT-INFO.txt, SHA256SUMS
The defaults are the release's: apk/cmdline.txt (the kernel command line) and apk/loader-params.txt.
BOOT-INFO.txt names the kernel release.
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
INITRD_CAP = 2 << 20
DTB_CAP = (2 << 20) - 4096
RELEASE_SLOT = "@KERNEL_RELEASE@"
FW_PATH = "firmware_class.path=/lib/modules/"
BANNER = re.compile(rb"Linux version ([0-9][!-~]*) \(")
RELEASE = re.compile(r"[0-9][A-Za-z0-9._+-]*")


def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for c in iter(lambda: f.read(1 << 20), b""):
            h.update(c)
    return h.hexdigest()


def die(msg):
    print(f"boot.py: {msg}", file=sys.stderr)
    sys.exit(1)


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
    if r.returncode:
        die(f"{' '.join(cmd[:3])} ... failed: {(r.stderr or r.stdout).strip()[-400:]}")
    return r.stdout


def one_line(path):
    lines = [l for l in open(path).read().splitlines() if l.strip()]
    if len(lines) != 1:
        die(f"{path} must hold one line")
    return lines[0].strip()


def image_release(path):
    """The kernel release in the Image's banner (one, or die)."""
    with open(path, "rb") as f:
        found = {m.decode("ascii", "replace") for m in BANNER.findall(f.read())}
    if len(found) != 1 or not RELEASE.fullmatch(next(iter(found))):
        die(f"{path}: {len(found)} kernel releases in a 'Linux version' banner, not one: {sorted(found)[:3]}")
    return found.pop()


def modules_release(path):
    """The one <release> of lib/modules/<release>/ in a modules tarball (or die)."""
    try:
        with tarfile.open(path) as t:
            rels = {n.split("/")[2] for n in t.getnames()
                    if n.lstrip("./").startswith("lib/modules/") and len(n.lstrip("./").split("/")) > 2}
    except (OSError, tarfile.TarError) as e:
        die(f"{path}: {e}")
    rels.discard("")
    if len(rels) != 1:
        die(f"{path}: {len(rels)} kernel releases under lib/modules/, not one")
    return rels.pop()


def fill_release(cmdline, release):
    """The command line with each @KERNEL_RELEASE@ replaced by release; every firmware_class.path under
    /lib/modules/ must then name that release."""
    out = cmdline.replace(RELEASE_SLOT, release)
    for w in out.split():
        if w.startswith(FW_PATH) and w[len(FW_PATH):].split("/", 1)[0] != release:
            die(f"the command line's {w} is not the kernel's release {release} (write {RELEASE_SLOT} there)")
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", required=True)
    ap.add_argument("--quest-kexec", default=os.path.join(HERE, "..", "loader"))
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--initramfs", required=True)
    ap.add_argument("--dtb", required=True)
    ap.add_argument("--iomem", required=True)
    c = ap.add_mutually_exclusive_group()
    c.add_argument("--cmdline-file", default=os.path.join(HERE, "cmdline.txt"))
    c.add_argument("--cmdline")
    ap.add_argument("--modules")
    ap.add_argument("--loader-params", default=os.path.join(HERE, "loader-params.txt"))
    ap.add_argument("--slot", type=int, default=32768)
    ap.add_argument("--console-login", action="store_true")
    ap.add_argument("--loader")
    ap.add_argument("--helpers")
    a = ap.parse_args()
    if not 4096 <= a.slot <= 1 << 20 or a.slot % 4096:
        die("--slot must be a multiple of 4096 between 4 KiB and 1 MiB")
    if bool(a.loader) != bool(a.helpers):
        die("--loader and --helpers go together")
    release = image_release(a.kernel)
    if a.modules and modules_release(a.modules) != release:
        die(f"{a.modules} is not the modules of kernel release {release}")
    cmdline = fill_release(a.cmdline if a.cmdline is not None else one_line(a.cmdline_file), release)
    params = one_line(a.loader_params)
    if "execute=1" not in params.split():
        die("the loader parameters lack execute=1")
    qk = os.path.abspath(a.quest_kexec)
    out = os.path.abspath(a.out)

    if os.path.exists(out):
        shutil.rmtree(out)
    p = os.path.join(out, "payload")
    os.makedirs(p)
    run([sys.executable, "-I", os.path.join(qk, "tools", "prepare.py"), "--kernel-image", a.kernel,
         "--initramfs", a.initramfs, "--live-dtb", a.dtb, "--iomem", a.iomem, "--keep-watchdog",
         "--cmdline", cmdline, "--output", p])
    for f, src in (("Image", a.kernel), ("initramfs", a.initramfs)):
        if sha(os.path.join(p, f)) != sha(src):
            die(f"prepare.py's {f} differs from its input")
    shutil.copyfile(os.path.join(p, "Image"), os.path.join(out, "kernel.img"))
    shutil.copyfile(os.path.join(p, "initramfs"), os.path.join(out, "initramfs.img"))

    dtb = os.path.join(out, "boot.dtb")
    shutil.copyfile(os.path.join(p, "boot.dtb"), dtb)
    run(["bash", os.path.join(qk, "tools", "handoff-dtb.sh"), dtb])
    start = int("".join(f"{int(x, 16):08x}" for x in
                        run(["fdtget", "-t", "x", dtb, "/chosen", "linux,initrd-start"]).split()), 16)
    ilen = os.path.getsize(os.path.join(out, "initramfs.img"))
    if ilen + a.slot > INITRD_CAP:
        die(f"initramfs {ilen} + slot {a.slot} is over the loader's 2 MiB")
    end = start + ilen + a.slot
    run(["fdtput", "-t", "x", dtb, "/chosen", "linux,initrd-end", f"{end >> 32:x}", f"{end & 0xffffffff:x}"])
    bootargs = run(["fdtget", dtb, "/chosen", "bootargs"]).strip()
    if bootargs != cmdline:
        die("boot.dtb's bootargs differ from the command line")
    if a.console_login:
        bootargs += " oqvr_boot_console=login"
        run(["fdtput", "-t", "s", dtb, "/chosen", "bootargs", bootargs])
    if os.path.getsize(dtb) > DTB_CAP:
        die("boot.dtb is over the handoff's 2 MiB - 4 KiB")

    with open(os.path.join(out, "loader-params.txt"), "w") as f:
        f.write(params + "\n")
    names = ["kernel.img", "initramfs.img", "boot.dtb"]
    if a.loader:
        for n, src in (("quest_kexec.ko", a.loader), ("marker_read.ko", os.path.join(a.helpers, "marker_read.ko")),
                       ("ion_secmap.ko", os.path.join(a.helpers, "ion_secmap.ko"))):
            shutil.copyfile(src, os.path.join(out, n))
            names.append(n)
    names.append("loader-params.txt")

    sums = {n: sha(os.path.join(out, n)) for n in names}
    with open(os.path.join(out, "SHA256SUMS"), "w") as f:
        f.write("".join(f"{sums[n]}  {n}\n" for n in names))
    with open(os.path.join(out, "BOOT-INFO.txt"), "w") as f:
        f.write(f"kernel {sha(a.kernel)}\ninitramfs {sha(a.initramfs)}\ndtb {sha(a.dtb)}\niomem {sha(a.iomem)}\n")
        rev = subprocess.run(["git", "-C", qk, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
        f.write(f"quest-kexec {rev or 'not a git checkout'}\n")
        f.write(f"initrd {start:#x}-{end:#x}: initramfs {ilen} + user slot {a.slot}\n")
        f.write(f"kernel release: {release}\n")
        f.write(f"console login: {'yes' if a.console_login else 'no'}\n")
        f.write(f"bootargs: {bootargs}\nloader-params: {params}\n")
        f.write("".join(f"{sums[n]}  {n}\n" for n in names))
    print(f"boot.py: {out}: initramfs {ilen} + slot {a.slot} = {ilen + a.slot} of {INITRD_CAP}; "
          f"boot.dtb {os.path.getsize(dtb)} bytes")


if __name__ == "__main__":
    main()
