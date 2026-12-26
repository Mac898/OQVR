#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""tables.py MODULE.ko: the self-check's tables as compiled into a loader module, as lines for check.c:

    release PREFIX                          each entry of qkx_known_releases
    sym NAME GROUPS KIND OPTIONAL MIN_SIZE  qkx_syms
    layout TYPE|- MEMBER OFFSET SIZE GROUPS ENUM    every *_layout table

An arm64 relocatable ELF64 file; both record types are 32 bytes (struct qkx_sym in selfcheck.c, struct qkx_layout in
qkx_internal.h).
"""
import struct
import sys


def main(path):
    d = open(path, "rb").read()
    if d[:6] != b"\x7fELF\x02\x01":
        sys.exit(f"{path}: not a little-endian ELF64 file")
    shoff, = struct.unpack_from("<Q", d, 40)
    shnum, = struct.unpack_from("<H", d, 60)
    sec = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + 64 * i) for i in range(shnum)]
    body = [b"" if s[1] == 8 else d[s[4]:s[4] + s[5]] for s in sec]
    symsec = next(i for i, s in enumerate(sec) if s[1] == 2)
    names = body[sec[symsec][6]]

    def text(b, off):
        return b[off:b.index(b"\0", off)].decode()

    syms = [struct.unpack_from("<IBBHQQ", body[symsec], 24 * i) for i in range(sec[symsec][5] // 24)]
    rel = {}
    for i, s in enumerate(sec):
        if s[1] == 4:
            for k in range(s[5] // 24):
                off, info, add = struct.unpack_from("<QQq", body[i], 24 * k)
                rel[s[7], off] = (info >> 32, add)

    def pointer(section, off):
        r = rel.get((section, off))
        if not r:
            return None
        _, _, _, shndx, value, _ = syms[r[0]]
        return text(body[shndx], value + r[1])

    seen = set()
    for name, info, _, shndx, value, size in syms:
        n = text(names, name)
        if info & 15 != 1 or n in seen:
            continue
        if n == "qkx_known_releases":
            for o in range(value, value + size, 8):
                print("release", pointer(shndx, o))
        elif n == "qkx_syms":
            for o in range(value, value + size, 32):
                groups, kind, opt, least = struct.unpack_from("<IBBxxI", body[shndx], o + 8)
                print("sym", pointer(shndx, o), groups, kind, opt, least)
        elif n.endswith("_layout"):
            for o in range(value, value + size, 32):
                off, sz, groups, enum = struct.unpack_from("<IIIB", body[shndx], o + 16)
                print("layout", pointer(shndx, o) or "-", pointer(shndx, o + 8), off, sz, groups, enum)
        else:
            continue
        seen.add(n)
    if "qkx_syms" not in seen:
        sys.exit(f"{path}: no self-check tables")


main(sys.argv[1])
