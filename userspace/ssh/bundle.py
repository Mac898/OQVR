#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Assemble the oqvr-ssh bundle: OUT/oqvr-ssh.tar.xz, deterministic (sorted ustar entries, uid/gid 0, mtime 0).

    ssh/SHA256SUMS            every file below, as ssh/...
    ssh/BUILD-INFO.txt        the build, compiler, sources and binary sha256s, HOST_NET
    ssh/bin/dropbear          static aarch64, localoptions.h (keys, or root's password hash; no forwarding)
    ssh/bin/nft               static aarch64 nftables (no CLI, no JSON)
    ssh/bin/oqvr-ssh          the headset script (filter | up GW | status | down | return)
    ssh/share/wlan0-in.nft    the wlan0 ingress rule set (wlan0-in.nft.in with HOST_NET)
    ssh/share/oqvr-ssh.conf   HOST_NET=...

HOST_NET=lease: no subnet is built in; the rule set accepts new SSH from the addresses in an empty set `lan`, and
`oqvr-ssh up GW [SRC ...]` puts wlan0's own leased subnet (address and prefix from DHCP) and any extra private source
subnets given into it, so a bundle works on any network. Everything else in the filter is the same.

Run by meta-oqvr's oqvr-ssh recipe. Prints the sha256 of the tarball and of SHA256SUMS. --bin holds the aarch64
binaries and their BUILD-INFO.txt.
"""
import argparse
import hashlib
import io
import ipaddress
import lzma
import os
import sys
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
# The headset's USB link; oqvr-ssh refuses a HOST_NET that overlaps it.
USB_NET = ipaddress.ip_network("10.42.0.0/24")
LEASE = "lease"
LEASE_SET = "\tset lan {\n\t\ttype ipv4_addr\n\t\tflags interval\n\t}\n\n"


def check_host_net(s):
    if s == LEASE:
        return LEASE
    net = ipaddress.ip_network(s, strict=True)
    if net.version != 4 or not 8 <= net.prefixlen <= 32:
        raise SystemExit(f"HOST_NET {s}: IPv4, prefix 8..32")
    if net.overlaps(USB_NET):
        raise SystemExit(f"HOST_NET {s} overlaps the USB link {USB_NET}")
    if net.is_loopback or net.is_multicast or net.is_unspecified:
        raise SystemExit(f"HOST_NET {s} is not a unicast subnet")
    return str(net)


def render_rules(host_net, recipe=HERE):
    with open(os.path.join(recipe, "wlan0-in.nft.in")) as f:
        text = f.read()
    if "@HOST_NET@" not in text:
        raise SystemExit("wlan0-in.nft.in: no @HOST_NET@: no rule names who may connect")
    if check_host_net(host_net) != LEASE:
        return text.replace("@HOST_NET@", check_host_net(host_net))
    head = "\ntable inet oqvr_wlan {\n"
    if text.count(head) != 1:
        raise SystemExit("wlan0-in.nft.in: want exactly one table definition")
    return text.replace("@HOST_NET@", "@lan").replace(head, head + LEASE_SET)


def _add(tar, name, data, mode):
    ti = tarfile.TarInfo(name)
    ti.size, ti.mode, ti.mtime, ti.uid, ti.gid, ti.uname, ti.gname = len(data), mode, 0, 0, 0, "root", "root"
    tar.addfile(ti, io.BytesIO(data))


def _dir(tar, name, mode=0o755):
    ti = tarfile.TarInfo(name)
    ti.type, ti.mode, ti.mtime, ti.uid, ti.gid, ti.uname, ti.gname = tarfile.DIRTYPE, mode, 0, 0, 0, "root", "root"
    tar.addfile(ti)


def make_tar(top, files, dirmode=0o755):
    """files: {relpath: (bytes, mode)} -> (tar.xz bytes, SHA256SUMS bytes). Deterministic.
    dirmode 0o700 makes a private bundle (e.g. keys): its SHA256SUMS is then 0600 as well."""
    sums = "".join(f"{hashlib.sha256(files[r][0]).hexdigest()}  {top}/{r}\n" for r in sorted(files)).encode()
    allf = dict(files)
    allf["SHA256SUMS"] = (sums, 0o644 if dirmode == 0o755 else 0o600)
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        dirs = {top}
        for r in allf:
            parts = r.split("/")[:-1]
            for i in range(len(parts)):
                dirs.add(top + "/" + "/".join(parts[:i + 1]))
        for d in sorted(dirs):
            _dir(tar, d, dirmode)
        for r in sorted(allf):
            _add(tar, f"{top}/{r}", allf[r][0], allf[r][1])
    xz = lzma.compress(raw.getvalue(), format=lzma.FORMAT_XZ, check=lzma.CHECK_CRC64, preset=9)
    return xz, sums


def bundle_files(bin_dir, recipe, host_net, rules):
    def rd(p):
        with open(p, "rb") as f:
            return f.read()
    info = rd(os.path.join(bin_dir, "BUILD-INFO.txt")) + f"host_net {host_net}\n".encode()
    return {
        "bin/dropbear": (rd(os.path.join(bin_dir, "dropbear")), 0o755),
        "bin/nft": (rd(os.path.join(bin_dir, "nft")), 0o755),
        "bin/oqvr-ssh": (rd(os.path.join(recipe, "oqvr-ssh")), 0o755),
        "share/wlan0-in.nft": (rules.encode(), 0o644),
        "share/oqvr-ssh.conf": (f"HOST_NET={host_net}\n".encode(), 0o644),
        "BUILD-INFO.txt": (info, 0o644),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True, help="the aarch64 binaries and their BUILD-INFO.txt")
    ap.add_argument("--host-net", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    host_net = check_host_net(a.host_net)
    rules = render_rules(host_net)
    files = bundle_files(a.bin, HERE, host_net, rules)
    xz, sums = make_tar("ssh", files)
    with open(os.path.join(a.out, "oqvr-ssh.tar.xz"), "wb") as f:
        f.write(xz)
    print(f"{hashlib.sha256(xz).hexdigest()}  oqvr-ssh.tar.xz ({len(xz)} bytes)")
    print(f"{hashlib.sha256(sums).hexdigest()}  ssh/SHA256SUMS")
    sys.stdout.write(sums.decode())


if __name__ == "__main__":
    main()
