#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""build-image.py: the release root image (rootfs.sqfs) from the stage-2 rootfs, the module tree and the bundles.

    rootfs/build-image.py --stage2 stage2.tar.gz --modules modules.tar.gz \
        --bundle opt/oqvr=oqvr-wv.tar.xz --bundle opt/oqvr=oqvr-ssh.tar.xz \
        --file opt/oqvr/lobby=PATH:0755 --file opt/oqvr/bin/oqvr-ctrllink=PATH:0755 --out DIR

Writes DIR/rootfs.sqfs (squashfs, gzip: the headset kernel has the zlib decompressor only), DIR/rootfs.sqfs.sha256,
DIR/IMAGE-INFO.txt (every input with its sha256, the tools) and DIR/CONTENTS.txt (every path, type, mode, owner,
size). The image is the read-only root the headset mounts at /stage2 when it comes up on its own.

What goes in, in this order (the first entry of a path wins for directories; two files on one path is an error):
  --stage2   the Alpine root (rootfs/build.sh), as it is: owners, modes, links
  --modules  the kernel's module tree (lib/modules/<release>/...). Its firmware/ directory is left empty: firmware is
             the headset's own and is read off it at run time, never shipped (it stays as the mount point)
  --bundle   DEST=TARBALL: a bundle's tree under DEST (owned by root)
  --file     DEST=SRC[:MODE]: one file (owned by root; MODE in octal, default 0644)
Then opt/oqvr/IMAGE-INFO.txt with the inputs' sha256s.

Every account of the stage-2 root is locked: in etc/shadow and etc/passwd, a password field that is not already
locked (`*`, `!...`, or passwd's `x` pointing at shadow) becomes `*`. The Alpine root comes with an empty root
password; the image has no password login at all. A root password reaches the headset as a hash at run time.

Nothing that looks like firmware, calibration, a key or a network credential may end up in the image: the build fails
on any such path (PRIVATE below), outside the few package files listed in ALLOWED.

--dev makes a development image for one's own headset instead, never a release: the module tree's firmware/ is kept
as it is in --modules, and each --dev-file DEST=SRC[:MODE] is added even where its path looks private (for example a
default calibration file). IMAGE-INFO.txt then says so on its first line. Such an image holds the device's firmware
and per-unit files: keep it private; never publish or ship it.

Reproducible: the same inputs and the same squashfs-tools give the same bytes (fixed times, no xattrs, entries in
input order, the tar stream built here). Needs `sqfstar` (squashfs-tools 4.6 or later) on the PATH or --sqfstar.
"""
import argparse
import hashlib
import io
import os
import re
import subprocess
import sys
import tarfile

PRIVATE = [
    r"(^|/)lib/firmware/.+",
    r"(^|/)lib/modules/[^/]+/firmware/.+",
    r"\.(mbn|mdt|b\d\d|fw|acdb|jsn|elf)$",
    r"(^|/)(a6\d\d_[^/]*|amss\d*\.bin|m3\.bin|Data\.msc|bdwlan[^/]*|regdb\.bin|CM710X[^/]*|CAMERA_ICP[^/]*)$",
    r"(^|/)(venus|adsp|cdsp|slpi|modem|wlanmdsp)[^/]*\.(bin|mdt|mbn)$",
    r"(^|/)(WCNSS_qcom_cfg\.ini|wlan_mac\.bin)$",
    r"(^|/)(persist|calibration|oqvr-user|oqvr/user)(/|$)",
    r"(^|/)(optics\.json|prox_cal\.txt|imu_calibration\.json|screen_offset\.json|uniformity\.json)$",
    r"(^|/)(authorized_keys|known_hosts|id_(rsa|ecdsa|ed25519)[^/]*|[^/]*host_[^/]*key[^/]*|host_ed25519)$",
    r"(^|/)(wpa_supplicant[^/]*\.conf|[^/]*\.psk|[^/]*\.p12|[^/]*\.jks|[^/]*\.keystore|[^/]*\.pem|[^/]*\.key)$",
]
# Package files whose names match PRIVATE but hold no secret (configuration schemas and public certificates).
ALLOWED = [
    r"^usr/share/dbus-1/system\.d/wpa_supplicant\.conf$",
    r"^etc/ssl/.+",
    r"^etc/ssl1\.1/.+",
    r"^usr/share/ca-certificates/.+",
    r"^usr/lib/python3[^/]*/.+",
    r"^usr/share/(vulkan|glvnd|X11|fonts)/.+",
]
ACCOUNT_FILES = ("etc/shadow", "etc/passwd")
FIRMWARE_DIR = re.compile(r"^lib/modules/[^/]+/firmware$")
FIRMWARE_TREE = re.compile(r"^lib/modules/[^/]+/firmware/")


def lock_accounts(path, data):
    """etc/shadow or etc/passwd with every password field that is not locked set to `*`."""
    out = []
    for line in data.decode("utf-8").splitlines(keepends=True):
        f = line.split(":")
        if len(f) > 2 and not (f[1].startswith(("*", "!")) or (path == "etc/passwd" and f[1] == "x")):
            f[1] = "*"
        out.append(":".join(f))
    return "".join(out).encode("utf-8")


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def norm(name):
    n = name
    while n.startswith("./"):
        n = n[2:]
    n = n.lstrip("/").rstrip("/")
    if n in ("", "."):
        return ""
    parts = n.split("/")
    if any(p in ("..", ".") for p in parts):
        raise SystemExit(f"build-image: refused member path {name!r}")
    return n


def is_private(path):
    if any(re.search(a, path) for a in ALLOWED):
        return False
    return any(re.search(p, path) for p in PRIVATE)


class Image:
    def __init__(self, out_tar, epoch, dev=False, dev_paths=()):
        self.tar = out_tar
        self.epoch = epoch
        self.dev = dev                     # a development image: firmware kept, dev_paths exempt from PRIVATE
        self.dev_paths = set(dev_paths)
        self.kept_fw = 0
        self.kinds = {}          # path -> 'd' | 'f'
        self.contents = []
        self.dropped_fw = 0

    def _dir(self, path, mode=0o755):
        ti = tarfile.TarInfo(path)
        ti.type = tarfile.DIRTYPE
        ti.mode = mode
        ti.mtime = self.epoch
        ti.uid = ti.gid = 0
        ti.uname = ti.gname = "root"
        self.add(ti, None, "synthetic")

    def parents(self, path):
        parts = path.split("/")[:-1]
        for i in range(1, len(parts) + 1):
            p = "/".join(parts[:i])
            if p not in self.kinds:
                self._dir(p)
            elif self.kinds[p] != "d":
                raise SystemExit(f"build-image: {p} is a file and a directory")

    def add(self, ti, fobj, origin):
        path = ti.name
        if path in self.kinds:
            if ti.isdir() and self.kinds[path] == "d":
                return
            raise SystemExit(f"build-image: {path} from {origin} is already in the image")
        if is_private(path) and not (self.dev and (path in self.dev_paths or FIRMWARE_TREE.match(path))):
            raise SystemExit(f"build-image: {path} from {origin} looks private (firmware, calibration, key or "
                             f"credential); refused")
        self.parents(path)
        self.kinds[path] = "d" if ti.isdir() else "f"
        self.tar.addfile(ti, fobj)
        kind = {tarfile.DIRTYPE: "d", tarfile.SYMTYPE: "l", tarfile.LNKTYPE: "h", tarfile.REGTYPE: "f",
                tarfile.AREGTYPE: "f", tarfile.CHRTYPE: "c", tarfile.BLKTYPE: "b", tarfile.FIFOTYPE: "p"}.get(ti.type, "?")
        extra = f" -> {ti.linkname}" if ti.issym() or ti.islnk() else ""
        self.contents.append(f"{kind} {ti.mode:04o} {ti.uid}:{ti.gid} {ti.size:>10} /{path}{extra}")

    def tarball(self, src, prefix, root_owned, modules=False):
        origin = os.path.basename(src)
        with tarfile.open(src, "r|*") as t:
            for m in t:
                n = norm(m.name)
                if not n:
                    continue
                if modules and FIRMWARE_TREE.match(n):
                    if not self.dev:
                        self.dropped_fw += 1
                        continue
                    self.kept_fw += 1
                if m.type not in (tarfile.REGTYPE, tarfile.AREGTYPE, tarfile.DIRTYPE, tarfile.SYMTYPE,
                                  tarfile.LNKTYPE, tarfile.CHRTYPE, tarfile.BLKTYPE, tarfile.FIFOTYPE):
                    raise SystemExit(f"build-image: {m.name} in {origin}: unsupported member type {m.type!r}")
                m.name = f"{prefix}/{n}" if prefix else n
                if m.islnk():
                    ln = norm(m.linkname)
                    m.linkname = f"{prefix}/{ln}" if prefix else ln
                if root_owned:
                    m.uid = m.gid = 0
                    m.uname = m.gname = "root"
                m.pax_headers = {}
                f = t.extractfile(m) if m.isreg() else None
                if f is not None and m.name in ACCOUNT_FILES:
                    data = lock_accounts(m.name, f.read())
                    m.size = len(data)
                    f = io.BytesIO(data)
                self.add(m, f, origin)

    def file(self, dest, data, mode, origin):
        ti = tarfile.TarInfo(norm(dest))
        ti.size = len(data)
        ti.mode = mode
        ti.mtime = self.epoch
        ti.uid = ti.gid = 0
        ti.uname = ti.gname = "root"
        self.add(ti, io.BytesIO(data), origin)


def split_dest(arg, what):
    if "=" not in arg:
        raise SystemExit(f"build-image: {what} wants DEST=SOURCE, got {arg!r}")
    d, s = arg.split("=", 1)
    return norm(d), s


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--stage2", required=True)
    ap.add_argument("--modules", required=True)
    ap.add_argument("--bundle", action="append", default=[], metavar="DEST=TARBALL")
    ap.add_argument("--file", action="append", default=[], metavar="DEST=SRC[:MODE]")
    ap.add_argument("--out", required=True)
    ap.add_argument("--name", default="rootfs.sqfs")
    ap.add_argument("--epoch", type=int, default=int(os.environ.get("SOURCE_DATE_EPOCH", "1767225600")))
    ap.add_argument("--sqfstar", default="sqfstar")
    ap.add_argument("--note", action="append", default=[], help="a line for IMAGE-INFO.txt")
    ap.add_argument("--dev", action="store_true", help="a development image (firmware kept, --dev-file allowed)")
    ap.add_argument("--dev-file", action="append", default=[], metavar="DEST=SRC[:MODE]",
                    help="with --dev: one file added even where its path looks private")
    a = ap.parse_args()
    if a.dev_file and not a.dev:
        raise SystemExit("build-image: --dev-file needs --dev (a development image)")

    files, dev_paths = [], []
    for f in a.file + a.dev_file:
        dest, src = split_dest(f, "--file")
        if f in a.dev_file:
            dev_paths.append(dest)
        mode = 0o644
        m = re.match(r"^(.*):([0-7]{3,4})$", src)
        if m:
            src, mode = m.group(1), int(m.group(2), 8)
        files.append((dest, src, mode))
    bundles = [split_dest(b, "--bundle") for b in a.bundle]

    os.makedirs(a.out, exist_ok=True)
    out = os.path.join(a.out, a.name)
    if os.path.exists(out):
        os.unlink(out)
    ver = subprocess.run([a.sqfstar, "-version"], capture_output=True, text=True).stdout.splitlines()
    ver = ver[0] if ver else "unknown"

    info = (["DEVELOPMENT IMAGE: carries the headset's firmware and per-unit files; private, never publish or ship"]
            if a.dev else [])
    info += [f"rootfs image: {a.name}", f"epoch: {a.epoch}", f"sqfstar: {ver}",
            "squashfs: gzip, 128 KiB blocks, no xattrs, all times = epoch", "inputs (sha256  role  name):"]
    info.append(f"{sha256_file(a.stage2)}  stage2  {os.path.basename(a.stage2)}")
    info.append(f"{sha256_file(a.modules)}  modules  {os.path.basename(a.modules)} "
                f"({'firmware/ kept (development image)' if a.dev else 'firmware/ left empty'})")
    for dest, src in bundles:
        info.append(f"{sha256_file(src)}  bundle /{dest}  {os.path.basename(src)}")
    for dest, src, mode in files:
        info.append(f"{sha256_file(src)}  file /{dest} {mode:04o}  {os.path.basename(src)}")
    info += [f"note: {n}" for n in a.note]
    info_txt = ("\n".join(info) + "\n").encode()

    cmd = [a.sqfstar, "-comp", "gzip", "-b", "131072", "-no-xattrs", "-mkfs-time", str(a.epoch),
           "-root-time", str(a.epoch), "-root-mode", "0755", "-root-uid", "0", "-root-gid", "0",
           "-default-mode", "0755", "-default-uid", "0", "-default-gid", "0", "-quiet", "-no-progress", out]
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE)
    try:
        with tarfile.open(fileobj=p.stdin, mode="w|", format=tarfile.GNU_FORMAT) as t:
            img = Image(t, a.epoch, a.dev, dev_paths)
            img.tarball(a.stage2, "", root_owned=False)
            img.tarball(a.modules, "", root_owned=False, modules=True)
            fw = [k for k in img.kinds if FIRMWARE_DIR.match(k)]
            for dest, src in bundles:
                img.tarball(src, dest, root_owned=True)
            for dest, src, mode in files:
                with open(src, "rb") as f:
                    img.file(dest, f.read(), mode, os.path.basename(src))
            img.file("opt/oqvr/IMAGE-INFO.txt", info_txt, 0o644, "IMAGE-INFO.txt")
    finally:
        try:
            p.stdin.close()
        except BrokenPipeError:
            # sqfstar stops reading at the tar end marker and may exit before the record padding after it is
            # flushed; a real failure shows in its exit status below.
            pass
    if p.wait() != 0:
        raise SystemExit(f"build-image: sqfstar exit {p.returncode}")

    mods = [k for k in img.kinds if re.match(r"^lib/modules/[^/]+/kernel$", k)]
    if not mods:
        raise SystemExit("build-image: the module tree has no lib/modules/<release>/kernel")
    digest = sha256_file(out)
    size = os.path.getsize(out)
    with open(out + ".sha256", "w") as f:
        f.write(f"{digest}  {a.name}\n")
    with open(os.path.join(a.out, "IMAGE-INFO.txt"), "wb") as f:
        f.write(info_txt + f"image: {digest}  {size} bytes\n".encode())
    with open(os.path.join(a.out, "CONTENTS.txt"), "w") as f:
        f.write("\n".join(img.contents) + "\n")
    print(f"build-image: {out} {size} bytes sha256 {digest}")
    print(f"build-image: {len(img.contents)} entries; module trees {', '.join('/' + m for m in mods)}; "
          f"firmware entries left out {img.dropped_fw}, kept {img.kept_fw} (dirs: {', '.join('/' + d for d in fw) or 'none'})"
          + ("; DEVELOPMENT IMAGE (private)" if a.dev else ""))


if __name__ == "__main__":
    sys.exit(main())
