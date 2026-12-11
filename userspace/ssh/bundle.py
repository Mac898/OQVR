#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Assemble the oqvr-ssh bundle: OUT/oqvr-ssh.tar.xz, deterministic (sorted ustar entries, uid/gid 0, mtime 0).

    ssh/SHA256SUMS            every file below, as ssh/...
    ssh/BUILD-INFO.txt        sources, image, compiler, binary sha256s (from in-container.sh), HOST_NET
    ssh/bin/dropbear          static aarch64, localoptions.h (keys, or root's password hash; no forwarding)
    ssh/bin/nft               static aarch64 nftables (no CLI, no JSON)
    ssh/bin/oqvr-ssh          the headset script (filter | up GW | status | down | return)
    ssh/share/wlan0-in.nft    the wlan0 ingress rule set (wlan0-in.nft.in with HOST_NET)
    ssh/share/wlan0-in.list   `nft -s list table inet oqvr_wlan` after loading it (the x86 nft of the same source,
                              in a rootless amd64 container's own network namespace): what `oqvr-ssh filter` compares
    ssh/share/oqvr-ssh.conf   HOST_NET=...
    ssh/share/wlan0-in.lease.list   (HOST_NET=lease only) the listing with LEASE_PLACEHOLDER in the set `lan`:
                              what `oqvr-ssh up` compares once it has put the leased subnet there

HOST_NET=lease: no subnet is built in; the rule set accepts new SSH from the addresses in an empty set `lan`, and
`oqvr-ssh up GW [SRC ...]` puts wlan0's own leased subnet (address and prefix from DHCP) and any extra private source
subnets given into it, so a bundle works on any network. Everything else in the filter is the same, and oqvr-ssh checks
that the live rules equal the built listing whatever the set holds.

Run by build.sh bundle. Prints the sha256 of the tarball and of SHA256SUMS. With --nft (a build-host nft of the same
source, e.g. inside a Yocto task) the listing runs that nft in a private user and network namespace instead of the
podman container, and --bin may point straight at the aarch64 binaries (BUILD-INFO.txt beside them).
"""
import argparse
import hashlib
import io
import ipaddress
import lzma
import os
import subprocess
import sys
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
# The headset's USB link; oqvr-ssh refuses a HOST_NET that overlaps it.
USB_NET = ipaddress.ip_network("10.42.0.0/24")
TABLE = "inet oqvr_wlan"
LEASE = "lease"
# A documentation subnet (TEST-NET-1) standing for the leased one in wlan0-in.lease.list; oqvr-ssh replaces it.
LEASE_PLACEHOLDER = "192.0.2.0/24"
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
    if text.count("@HOST_NET@") != 2:
        raise SystemExit("wlan0-in.nft.in: want exactly two @HOST_NET@ (SSH, mDNS answers)")
    if check_host_net(host_net) != LEASE:
        return text.replace("@HOST_NET@", check_host_net(host_net))
    head = "\ntable inet oqvr_wlan {\n"
    if text.count(head) != 1:
        raise SystemExit("wlan0-in.nft.in: want exactly one table definition")
    return text.replace("@HOST_NET@", "@lan").replace(head, head + LEASE_SET)


def _private_netns():
    """In the child before exec: a new user namespace (this user as root in it) with its own network namespace, so
    nft can load and list a table without privileges on the host and without touching the host's rules."""
    uid, gid = os.getuid(), os.getgid()
    os.unshare(os.CLONE_NEWUSER | os.CLONE_NEWNET)
    for name, text in (("setgroups", "deny"), ("uid_map", f"0 {uid} 1"), ("gid_map", f"0 {gid} 1")):
        with open(f"/proc/self/{name}", "w") as f:
            f.write(text)


def live_listing(rules, nft_x86, work, image, lease_element=None, local=False):
    """Load the rules twice with the x86 nft in a fresh rootless container (its own netns), list the table stateless;
    with lease_element, first add it to the set `lan` (oqvr-ssh up's element line). local: run nft_x86 directly in a
    private user and network namespace instead of the container."""
    os.makedirs(work, exist_ok=True)
    with open(os.path.join(work, "wlan0-in.nft"), "w") as f:
        f.write(rules)
    n, w = (nft_x86, work) if local else ("/n/nft", "/w")
    add = f"{n} add element {TABLE} lan '{{ {lease_element} }}'; " if lease_element else ""
    script = f"set -e; {n} -f {w}/wlan0-in.nft; {n} -f {w}/wlan0-in.nft; " + add + f"{n} -s list table " + TABLE
    if local:
        p = subprocess.run(["sh", "-c", script], capture_output=True, text=True, timeout=300,
                           preexec_fn=_private_netns)
    else:
        p = subprocess.run(["podman", "run", "--rm", "--arch", "amd64", "--network", "none", "--cap-add", "NET_ADMIN",
                            "-v", f"{os.path.dirname(nft_x86)}:/n:ro", "-v", f"{work}:/w:ro", image, "sh", "-c",
                            script], capture_output=True, text=True, timeout=300)
    if p.returncode:
        raise SystemExit(f"nft load/list failed (rc {p.returncode}): {p.stderr.strip()[:400]}")
    return p.stdout


def strip_elements(listing):
    """The listing without the set's `elements = { ... }` lines (as oqvr-ssh's filter_check takes them out)."""
    out, on = [], False
    for line in listing.splitlines(keepends=True):
        if line.lstrip(" \t").startswith("elements = {"):
            on = True
        if not on:
            out.append(line)
        if on and "}" in line:
            on = False
    return "".join(out)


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


def bundle_files(bin_dir, recipe, host_net, listing, rules, lease_listing=None):
    def rd(p):
        with open(p, "rb") as f:
            return f.read()
    extra = {}
    if host_net == LEASE:
        if not lease_listing or LEASE_PLACEHOLDER not in lease_listing or LEASE_PLACEHOLDER in listing:
            raise SystemExit("HOST_NET=lease needs the listing with the placeholder element (and the empty one without)")
        extra["share/wlan0-in.lease.list"] = (lease_listing.encode(), 0o644)
    info = rd(os.path.join(bin_dir, "BUILD-INFO.txt")) + f"host_net {host_net}\n".encode()
    return {**extra,
        "bin/dropbear": (rd(os.path.join(bin_dir, "dropbear")), 0o755),
        "bin/nft": (rd(os.path.join(bin_dir, "nft")), 0o755),
        "bin/oqvr-ssh": (rd(os.path.join(recipe, "oqvr-ssh")), 0o755),
        "share/wlan0-in.nft": (rules.encode(), 0o644),
        "share/wlan0-in.list": (listing.encode(), 0o644),
        "share/oqvr-ssh.conf": (f"HOST_NET={host_net}\n".encode(), 0o644),
        "BUILD-INFO.txt": (info, 0o644),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True, help="the aarch64 binaries (in-container.sh output)")
    ap.add_argument("--host-net", required=True)
    ap.add_argument("--image", help="the amd64 image that lists the rules (without --nft)")
    ap.add_argument("--nft", help="a build-host nft of the same source, run in a private namespace (no container)")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    if not a.nft and not a.image:
        ap.error("--image or --nft")
    host_net = check_host_net(a.host_net)
    rules = render_rules(host_net)
    local = bool(a.nft)
    if local:
        nft_x86 = os.path.abspath(a.nft)
    else:
        nft_x86 = os.path.join(os.path.dirname(os.path.abspath(a.bin)), "x86_64", "nft")
    listing = live_listing(rules, nft_x86, os.path.join(a.out, "listing-work"), a.image, local=local)
    lease_listing = None
    if host_net == LEASE:
        lease_listing = live_listing(rules, nft_x86, os.path.join(a.out, "listing-work-lease"), a.image,
                                     LEASE_PLACEHOLDER, local=local)
        # oqvr-ssh checks the live table as the built listing once the set's elements are taken out: that must hold for
        # one element and for several (nft may wrap a long element list over lines).
        many = ", ".join(f"10.{i}.0.0/16" for i in range(1, 21)) + ", 192.168.7.7"
        many_listing = live_listing(rules, nft_x86, os.path.join(a.out, "listing-work-many"), a.image, many,
                                    local=local)
        for lst, what in ((lease_listing, "one element"), (many_listing, "21 elements")):
            if strip_elements(lst) != listing:
                raise SystemExit(f"the listing with {what}, its elements taken out, is not the empty listing")
    files = bundle_files(a.bin, HERE, host_net, listing, rules, lease_listing)
    xz, sums = make_tar("ssh", files)
    with open(os.path.join(a.out, "oqvr-ssh.tar.xz"), "wb") as f:
        f.write(xz)
    print(f"{hashlib.sha256(xz).hexdigest()}  oqvr-ssh.tar.xz ({len(xz)} bytes)")
    print(f"{hashlib.sha256(sums).hexdigest()}  ssh/SHA256SUMS")
    sys.stdout.write(sums.decode())


if __name__ == "__main__":
    main()
