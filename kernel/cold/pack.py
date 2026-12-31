#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A boot image with which an unlocked headset's boot loader starts our kernel. Host only; needs dtc and fdtoverlay.
Nothing here has run on a headset. It writes one new file and sends nothing.

    pack.py ram      --image Image --dtb COLD.dtb --initramfs F --overlay BOARD --out FILE
    pack.py recovery --image Image --dtb COLD.dtb --initramfs F [--subtype N ...] --out FILE

COLD.dtb is a kernel build's sm8250-oculus-hollywood-cold-shell.dtb (first) or -cold.dtb. The one without "cold" is for
a start from Android and is refused.

ram: for a start from memory, which writes nothing on the headset. The boot loader then applies the vendor's own board
     overlay to whatever tree it gets, and stops if a label is missing. BOARD is the headset's own dtbo image, or one
     overlay out of it. Every label it names is given a node of its own that no driver looks at. The overlay is then
     applied here, and the image refused if anything outside those nodes changes.
recovery: for a recovery partition. The boot loader takes the overlay from inside the image: one for each board
     subtype, that changes nothing. By default 17 and 18, the two retail boards.

The command line (--cmdline-file, by default cmdline.txt here) goes into the tree: the boot loader keeps the tree's
and adds its own words behind it.
"""
import argparse
import gzip
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "tools"))
import dtb_delta  # noqa: E402

PAGE = 4096
MSM_ID = "<356 0x20001>"        # SM8250 v2.1, as in the vendor kernel's kona-v2.1.dtsi
BOARD = 64                      # the variant in every hollywood overlay's qcom,board-id
SUBTYPES = (17, 18)             # hollywood-dvt-overlay.dts, hollywood-pvt-b-overlay.dts
DTBO_MAGIC = 0xD7B7AB1E
FDT_MAGIC = 0xD00DFEED
STUBS = "boot-loader-overlay"
TREE_MAX = (2 << 20) - (64 << 10)       # the boot loader edits the tree in 2 MiB; room for its additions
MEMORY = 256 << 20                      # what it has for kernel, ramdisk and tree
RECOVERY = 64 << 20                     # the partition


class Refused(Exception):
    pass


def run(*cmd, data=None):
    p = subprocess.run(cmd, input=data, capture_output=True)
    if p.returncode:
        raise Refused(f"{cmd[0]}: {p.stderr.decode(errors='replace').strip()[-400:]}")
    return p.stdout


def overlays(data):
    """The overlays in a dtbo image, or the one that data is."""
    if len(data) >= 32 and struct.unpack_from(">I", data)[0] == DTBO_MAGIC:
        _, total, _, esize, count, at = struct.unpack_from(">6I", data)
        if esize < 8 or not 0 < count <= 64 or at + esize * count > min(total, len(data)):
            raise Refused("the dtbo image's table is damaged")
        out = []
        for i in range(count):
            size, off = struct.unpack_from(">2I", data, at + i * esize)
            if off + size > len(data) or size < 40:
                raise Refused(f"overlay {i} of the dtbo image is cut off")
            out.append(data[off:off + size])
        return out
    if len(data) >= 40 and struct.unpack_from(">I", data)[0] == FDT_MAGIC:
        return [data]
    raise Refused("not a dtbo image or an overlay")


def labels(nodes):
    """The labels that an overlay (dtb_delta's nodes) takes from the tree it is applied to."""
    fix = [p for p in nodes if p.endswith("__fixups__") and not p.endswith("__local_fixups__")]
    names = sorted(nodes[fix[0]]) if fix else []
    bad = [n for n in names if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", n)]
    if bad:
        raise Refused(f"label {bad[0]!r}")
    return names


def nodes_of(dtb):
    return dtb_delta.parse(dtb_delta.decompile(str(dtb)))


def root_of(nodes):
    return nodes.get("/", {})


def check_tree(nodes):
    text = " ".join(v for n in nodes.values() for v in n.values())
    if "oculus,hollywood-apps-smmu-inherit" in text:
        raise Refused("this tree is for a start from Android: nothing could use the SMMU after the boot loader")
    if any(p == "qcom,pmic-id" or p == "qcom,pmic-id-size" for p in root_of(nodes)):
        raise Refused("the tree has qcom,pmic-id cells: the headset can hang in its boot loader with them")
    if '"oculus,hollywood"' not in root_of(nodes).get("compatible", ""):
        raise Refused("not a tree of this headset")


def cmdline(path, image):
    words = " ".join(w for line in Path(path).read_text().splitlines() if not line.startswith("#") for w in line.split())
    m = re.search(rb"Linux version (\d\S*) \(", image)
    if not m:
        raise Refused("no kernel release in the Image")
    words = words.replace("@KERNEL_RELEASE@", m.group(1).decode())
    if not words or re.search(r'["\\@]|[^ -~]', words):
        raise Refused("the command line is empty or has a character it cannot have")
    return words


def make_tree(dtb, extra, tmp):
    """dtb plus the source text extra, compiled with symbols."""
    src = run("dtc", "-q", "-I", "dtb", "-O", "dts", str(dtb)).decode()
    f = tmp / "tree.dts"
    f.write_text(src + extra)
    out = tmp / "tree.dtb"
    run("dtc", "-q", "-@", "-I", "dts", "-O", "dtb", "-o", str(out), str(f))
    return out


def add_ids(words, board):
    return (f"\n/ {{\n\tqcom,msm-id = {MSM_ID};\n\tqcom,board-id = <{board}>;\n"
            f"\tchosen {{ bootargs = \"{words}\"; }};\n}};\n")


def ram_tree(dtb, words, blob, tmp):
    boards = []
    for i, o in enumerate(overlays(blob)):
        f = tmp / f"board{i}.dtbo"
        f.write_bytes(o)
        boards.append((f, nodes_of(f)))
    need = sorted({n for _, nodes in boards for n in labels(nodes)})
    if not need:
        raise Refused("no overlay here names a label: is this the headset's dtbo image?")
    stubs = "".join(f"\t\t{n}: {n} {{ }};\n" for n in need)
    tree = make_tree(dtb, add_ids(words, "0 0") + f"/ {{\n\t{STUBS} {{\n{stubs}\t}};\n}};\n", tmp)

    # what the boot loader will do, for each board
    ours = (f"/{STUBS}", "/__symbols__")
    before = {p: v for p, v in nodes_of(tree).items() if not p.startswith(ours)}
    for f, _ in boards:
        out = tmp / "applied.dtb"
        run("fdtoverlay", "-i", str(tree), "-o", str(out), str(f))
        if out.stat().st_size > TREE_MAX:
            raise Refused(f"the tree is {out.stat().st_size} bytes with an overlay, more than the {TREE_MAX} there is room for")
        after = {p: v for p, v in nodes_of(out).items() if not p.startswith(ours)}
        diff = sorted(p for p in before.keys() | after.keys() if before.get(p) != after.get(p))
        if diff:
            raise Refused(f"an overlay changes our tree at {diff[0]}")
    print(f"{len(boards)} board overlays apply, {len(need)} labels, nothing else changed")
    return tree.read_bytes(), b""


def recovery_tree(dtb, words, subtypes, tmp):
    tree = make_tree(dtb, add_ids(words, "0 0"), tmp)
    blobs = []
    for n in subtypes:
        f = tmp / f"empty{n}.dts"
        f.write_text(f'/dts-v1/;\n/plugin/;\n/ {{\n\tcompatible = "qcom,kona";\n\tqcom,board-id = <{BOARD} {n}>;\n'
                     '\tfragment@0 {\n\t\ttarget-path = "/chosen";\n\t\t__overlay__ { oqvr,board = "hollywood"; };\n\t};\n};\n')
        o = tmp / f"empty{n}.dtbo"
        run("dtc", "-q", "-@", "-I", "dts", "-O", "dtb", "-o", str(o), str(f))
        run("fdtoverlay", "-i", str(tree), "-o", str(tmp / "applied.dtb"), str(o))
        blobs.append(o.read_bytes())
    at = 32 + 32 * len(blobs)
    table = b""
    for b in blobs:
        table += struct.pack(">8I", len(b), at, 0, 0, 0, 0, 0, 0)
        at += len(b)
    return tree.read_bytes(), struct.pack(">8I", DTBO_MAGIC, at, 32, 32, len(blobs), 32, PAGE, 0) + table + b"".join(blobs)


def pad(b):
    return b + bytes(-len(b) % PAGE)


def boot_image(kernel, ramdisk, dtb, dtbo):
    """Android's boot image, header version 2 (its bootimg.h). The boot loader works out the addresses itself."""
    digest = hashlib.sha1()
    for part in (kernel, ramdisk, b"", dtbo, dtb):
        digest.update(part + struct.pack("<I", len(part)))
    dtbo_at = PAGE + len(pad(kernel)) + len(pad(ramdisk)) if dtbo else 0
    head = struct.pack("<8s10I16s512s32s1024sIQIIQ", b"ANDROID!", len(kernel), 0x8000, len(ramdisk), 0x1000000,
                       0, 0, 0x100, PAGE, 2, 0, b"", b"", digest.digest(), b"", len(dtbo), dtbo_at, 1660, len(dtb), 0x1F00000)
    assert len(head) == 1660
    return pad(head) + pad(kernel) + pad(ramdisk) + pad(dtbo) + pad(dtb)


def build(a):
    kernel, ramdisk = Path(a.image).read_bytes(), Path(a.initramfs).read_bytes()
    if kernel[56:60] != b"ARM\x64":
        raise Refused("not an arm64 Image")
    if ramdisk[:2] != b"\x1f\x8b" or not gzip.decompress(ramdisk).startswith(b"070701"):
        raise Refused("not a gzipped initramfs")
    check_tree(nodes_of(a.dtb))
    words = cmdline(a.cmdline_file, kernel)
    with tempfile.TemporaryDirectory() as d:
        if a.entry == "ram":
            tree, dtbo = ram_tree(a.dtb, words, Path(a.overlay).read_bytes(), Path(d))
        else:
            tree, dtbo = recovery_tree(a.dtb, words, a.subtype or SUBTYPES, Path(d))
    if len(tree) > TREE_MAX:
        raise Refused(f"the tree is {len(tree)} bytes, more than the {TREE_MAX} there is room for")
    in_memory = struct.unpack_from("<Q", kernel, 16)[0]         # with its BSS
    if in_memory + len(ramdisk) + (4 << 20) > MEMORY:
        raise Refused(f"kernel and initramfs take {in_memory + len(ramdisk)} bytes of the {MEMORY} the boot loader has for them")
    img = boot_image(kernel, ramdisk, tree, dtbo)
    if a.entry == "recovery" and len(img) > RECOVERY:
        raise Refused(f"the image is {len(img)} bytes, the recovery partition {RECOVERY}")
    return img


def write_new(path, data):
    """A new file. Never one that exists, a device node least of all."""
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o644)
    with os.fdopen(fd, "wb") as f:
        f.write(data)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="entry", required=True)
    for name in ("ram", "recovery"):
        p = sub.add_parser(name)
        for o in ("image", "dtb", "initramfs", "out"):
            p.add_argument("--" + o, required=True)
        p.add_argument("--cmdline-file", default=HERE / "cmdline.txt")
        if name == "ram":
            p.add_argument("--overlay", required=True)
        else:
            p.add_argument("--subtype", type=int, action="append", choices=range(1, 256), metavar="N")
    a = ap.parse_args(argv)
    try:
        img = build(a)
        write_new(a.out, img)
    except (Refused, RuntimeError, OSError, gzip.BadGzipFile) as e:
        print(f"pack.py: {e}", file=sys.stderr)
        return 1
    print(f"{a.out}: {len(img)} bytes, sha256 {hashlib.sha256(img).hexdigest()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
