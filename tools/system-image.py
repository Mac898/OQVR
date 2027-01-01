#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make and check the system image of headsets with an unlocked bootloader. Host only; needs openssl 3 and unsquashfs.

  system-image.py make RELEASE --key KEY.pem --pub PUB.pem --out FILE [--dtb boot.dtb]
                                              the image of a release directory, signed. openssl asks for the passphrase.
                                              The starter needs the device tree as apk/boot.py prepares it: --dtb
  system-image.py check FILE --pub PUB.pem    prints the image's version, or says why it is refused (exit 1)

KEY and PUB are an Ed25519 key pair in PEM. An image is the contents of one of the two system partitions. Numbers are
little-endian:

         0  "OQVRSYS1", the manifest's length (4 bytes), zeros up to 16, the signature of the manifest (64 bytes)
      4096  the manifest: JSON, at most 60 KiB
     64 KiB  64 KiB for the headset's own notes on this system (tried, good); zeros in the file
    128 KiB  32 KiB for a second signature of the manifest: its algorithm's number and its length (4 bytes each), the
             signature, zeros. All zeros: none, as in every image made today
      1 MiB  the parts, each at a multiple of 4096: kernel, device tree, initramfs, loaders, root image

Everything between them is zeros. The second signature is the one part of a file that the first does not cover: anybody
can change or clear it. It is room for a post-quantum algorithm, and no number is given out yet. The rules:

  - The Ed25519 signature is always required.
  - A reader without a second key checks the length and the zeros behind it, and ignores the rest, whatever the number
    says. So an image with both signatures installs with the readers of today.
  - A reader with a second key requires both, of every image. No second signature, an algorithm it does not know and a
    signature that does not fit are the same to it: refused. It never falls back to Ed25519 alone, and it does not take
    from the manifest whether there should be a second one: whoever can forge Ed25519 writes that manifest. So clearing
    the area gains nothing.
  - An older image gets a second signature by filling the area; its manifest and first signature stay as they are.

The manifest:

  format "oqvr-system", format_version 1, model, version (MAJOR.MINOR.PATCH, -preN for a test release),
  release (the id of the release directory), size (the whole file),
  parts [{name, role, fs_type, offset, length, sha256}]

installer/image.js is the same check in the web installer.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile

MAGIC = b"OQVRSYS1"
MODEL = "hollywood"
BLOCK = 4096
MANIFEST_MAX = 60 << 10
PARTS_AT = 1 << 20
SLOT = 1 << 30              # a system partition; a larger image would be written over what lies behind it
SIG_AT, SIG_LEN = 16, 64
SECOND_AT, SECOND_LEN = 128 << 10, 32 << 10      # ML-DSA-87 needs 4627 bytes, SLH-DSA-128s 7856
ROLES = ("kernel", "dtb", "initramfs", "loaders", "rootfs")     # exactly one part of each
VERSION = re.compile(r"\d{1,4}\.\d{1,4}\.\d{1,4}(-pre\d{1,6})?")
NAME = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_.+-]*(/[A-Za-z0-9_][A-Za-z0-9_.+-]*)*")
SHA = re.compile(r"[0-9a-f]{64}")


class Refused(Exception):
    pass


def openssl(*args):
    # stdin and the terminal stay the user's: openssl asks for the key's passphrase there
    return subprocess.run(("openssl", *args), stdout=subprocess.PIPE, stderr=subprocess.PIPE)


def signature_ok(manifest, sig, pub):
    with tempfile.TemporaryDirectory() as d:
        for name, data in (("m", manifest), ("s", sig)):
            with open(os.path.join(d, name), "wb") as f:
                f.write(data)
        p = openssl("pkey", "-pubin", "-in", pub, "-noout", "-text")
        if p.returncode or b"ED25519" not in p.stdout.upper():
            raise Refused(f"{pub} is not an Ed25519 public key")
        return openssl("pkeyutl", "-verify", "-pubin", "-inkey", pub, "-rawin", "-in", os.path.join(d, "m"),
                       "-sigfile", os.path.join(d, "s")).returncode == 0


def number(v):
    return isinstance(v, int) and not isinstance(v, bool) and v >= 0


# ---- check ----------------------------------------------------------------------------------------------------------
def read_manifest(raw, size, pub):
    """The manifest in raw, the file's first PARTS_AT bytes; size is the file's."""
    if raw[:8] != MAGIC:
        raise Refused("not a system image")
    if size > SLOT:
        raise Refused(f"the file has {size} bytes, a system partition {SLOT}")
    n = int.from_bytes(raw[8:12], "little")
    if len(raw) < PARTS_AT or not 0 < n <= MANIFEST_MAX:
        raise Refused("damaged: the header is incomplete")
    manifest = raw[BLOCK:BLOCK + n]
    if not signature_ok(manifest, raw[SIG_AT:SIG_AT + SIG_LEN], pub):
        raise Refused("the signature does not fit: damaged, or not signed with the release key")
    second = raw[SECOND_AT:SECOND_AT + SECOND_LEN]
    if any(raw[12:SIG_AT]) or any(raw[SIG_AT + SIG_LEN:BLOCK]) or any(raw[BLOCK + n:SECOND_AT]) or any(raw[SECOND_AT + SECOND_LEN:]):
        raise Refused("damaged: data outside the signature")
    algorithm, length = (int.from_bytes(second[i:i + 4], "little") for i in (0, 4))
    if (algorithm == 0) != (length == 0) or length > SECOND_LEN - 8 or any(second[8 + length:]):
        raise Refused(f"damaged: the second signature (algorithm {algorithm}, {length} bytes) does not fit its place")
    m = json.loads(manifest)
    if m.get("format") != "oqvr-system" or m.get("format_version") != 1:
        raise Refused("made for a newer installer")
    if m["model"] != MODEL:
        raise Refused(f"made for another headset ({m['model']}, not {MODEL})")
    if m["size"] != size:
        raise Refused(f"incomplete: {size} bytes of {m['size']}")
    if not VERSION.fullmatch(m["version"]):
        raise Refused(f"version {m['version']!r} has another shape")
    end, names = PARTS_AT, set()
    for p in m["parts"]:
        if not (NAME.fullmatch(p["name"]) and p["name"] not in names and SHA.fullmatch(p["sha256"])
                and number(p["offset"]) and number(p["length"]) and p["length"]
                and p["offset"] % BLOCK == 0 and end <= p["offset"] < end + BLOCK):
            raise Refused(f"part {p['name']!r} is out of place")
        names.add(p["name"])
        end = p["offset"] + p["length"]
    if -(-end // BLOCK) * BLOCK != size:
        raise Refused(f"the parts end at {end}, the file at {size}")
    roles = [p["role"] for p in m["parts"]]
    if any(roles.count(r) != 1 for r in ROLES):
        raise Refused(f"needs one part each of {', '.join(ROLES)}; has {', '.join(sorted(set(roles)))}")
    return m


def check(path, pub):
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        m = read_manifest(f.read(PARTS_AT), size, pub)
        for p in m["parts"]:
            if any(f.read(p["offset"] - f.tell())):
                raise Refused(f"damaged: data before {p['name']}")
            h, left = hashlib.sha256(), p["length"]
            while left:
                b = f.read(min(left, 1 << 20))
                if not b:
                    raise Refused(f"incomplete: {p['name']} is cut short")
                h.update(b)
                left -= len(b)
            if h.hexdigest() != p["sha256"]:
                raise Refused(f"damaged: {p['name']} has sha256 {h.hexdigest()[:12]}, the manifest {p['sha256'][:12]}")
        if any(f.read()):
            raise Refused("damaged: data after the last part")
    return m


# ---- make -----------------------------------------------------------------------------------------------------------
def release_parts(d):
    """(release id, [(name, role, fs_type, path, sha256)]) of a release directory."""
    with open(os.path.join(d, "manifest.json"), "rb") as f:
        raw = f.read()
    rel = json.loads(raw)
    if rel.get("machine") != "quest2":
        raise Refused(f"{d} is a release for {rel.get('machine')!r}, not quest2")
    parts = []
    for role, name, theirs in (("kernel", "Image", "kernel"), ("dtb", "board.dtb", "dtb"),
                               ("initramfs", "initramfs.cpio.gz", "initramfs"), ("loaders", "loaders.json", "loader"),
                               ("rootfs", "rootfs.sqfs", "rootfs")):
        found = [a for a in rel["artifacts"] if a["role"] == theirs]
        if len(found) != 1:
            raise Refused(f"{d} has {len(found)} files of the role {theirs}, not one")
        parts.append((name, role, "squashfs" if role == "rootfs" else "raw",
                      os.path.join(d, os.path.basename(found[0]["name"])), found[0]["sha256"]))
    with open(parts[3][3], "rb") as f:
        groups = json.load(f)["groups"]
    modules = [(e["asset"], "loader", "raw", os.path.join(d, e["asset"]), e["sha256"])
               for g in groups for e in (g["loader"], *(h for h in g["helpers"].values() if isinstance(h, dict)))]
    return hashlib.sha256(raw).hexdigest()[:16], parts[:4] + modules + parts[4:]


def make(release, key, pub, out, dtb=None):
    rid, parts = release_parts(release)
    if dtb:
        with open(dtb, "rb") as f:
            sha = hashlib.sha256(f.read()).hexdigest()
        parts = [(n, r, fs, dtb, sha) if r == "dtb" else (n, r, fs, path, s) for n, r, fs, path, s in parts]
    p = subprocess.run(["unsquashfs", "-cat", parts[-1][3], "usr/share/oqvr-update/version"], capture_output=True, text=True)
    version = p.stdout.strip()
    if p.returncode or not VERSION.fullmatch(version):
        raise Refused(f"the root image names no version ({version or p.stderr.strip()[-200:]})")
    m = {"format": "oqvr-system", "format_version": 1, "model": MODEL, "version": version, "release": rid, "parts": []}
    tmp = out + ".part"
    try:
        with open(tmp, "wb") as f:
            f.seek(PARTS_AT)
            for name, role, fs, path, sha in parts:
                at, h = f.tell(), hashlib.sha256()
                with open(path, "rb") as src:
                    for b in iter(lambda: src.read(1 << 20), b""):
                        h.update(b)
                        f.write(b)
                if h.hexdigest() != sha:
                    raise Refused(f"{path} has sha256 {h.hexdigest()[:12]}, the release says {sha[:12]}")
                m["parts"].append({"name": name, "role": role, "fs_type": fs, "offset": at, "length": f.tell() - at,
                                   "sha256": sha})
                f.write(bytes(-f.tell() % BLOCK))
            m["size"] = f.tell()
            manifest = json.dumps(m, indent=1, sort_keys=True).encode()
            if len(manifest) > MANIFEST_MAX:
                raise Refused(f"the manifest has {len(manifest)} bytes, the most is {MANIFEST_MAX}")
            with tempfile.NamedTemporaryFile() as t:
                t.write(manifest)
                t.flush()
                p = openssl("pkeyutl", "-sign", "-inkey", key, "-rawin", "-in", t.name)
            if p.returncode or len(p.stdout) != SIG_LEN:
                raise Refused(f"not signed: {p.stderr.decode(errors='replace').strip()[-300:] or 'not an Ed25519 key'}")
            f.seek(0)
            f.write(MAGIC + len(manifest).to_bytes(4, "little") + bytes(4) + p.stdout)
            f.seek(BLOCK)
            f.write(manifest)
        check(tmp, pub)
        os.replace(tmp, out)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)
    return m


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("make")
    p.add_argument("release")
    p.add_argument("--key", required=True)
    p.add_argument("--pub", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--dtb")
    p = sub.add_parser("check")
    p.add_argument("file")
    p.add_argument("--pub", required=True)
    a = ap.parse_args()
    try:
        m = make(a.release, a.key, a.pub, a.out, a.dtb) if a.cmd == "make" else check(a.file, a.pub)
    except (Refused, OSError, KeyError, TypeError, ValueError) as e:
        print(f"system-image: {e if isinstance(e, (Refused, OSError)) else f'malformed: {e!r}'}", file=sys.stderr)
        return 1
    print(f"{m['version']} for {m['model']}, release {m['release']}, {len(m['parts'])} parts, {m['size']} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
