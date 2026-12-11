#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""plan_repin.py: the bring-up plan for your own kernel build: same modules, order, parameters and checks, new pins.

    initramfs/plan_repin.py bringup.plan modules.tar.gz OUT [--pin NAME=VALUE ...] [--start menud]

A kernel built from the series gets its own release string (the git hash of the applied series), so its modules
differ from the release's by their vermagic, and so does every sha256 in bringup.plan. This writes the plan with the
`release` line and each `mod` line's `sha256:` taken from the modules tarball (kernel/build.sh's tree packed as
`lib/modules/<release>/...`). Nothing else changes; a module the plan names but the tarball lacks is an error.
--pin replaces a `pin NAME` line's value (for example oqvr-ssh-sums or oqvr-ctrllink, when your bundles differ).
--start menud adds the line `start menud` after the pins (once): oqvr-bringup then starts the menus' backend
(an initramfs built with build.py --menud).
The kernel command line names the release too (apk/cmdline.txt, firmware_class.path): change it to match.
"""
import argparse
import hashlib
import re
import sys
import tarfile


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("plan")
    ap.add_argument("modules")
    ap.add_argument("out")
    ap.add_argument("--pin", action="append", default=[], metavar="NAME=VALUE")
    ap.add_argument("--start", action="append", default=[], choices=["menud"])
    a = ap.parse_args()
    pins = dict(p.split("=", 1) for p in a.pin)

    kos, rels = {}, set()
    with tarfile.open(a.modules, "r:*") as t:
        for m in t:
            g = re.match(r"^(?:\./)?lib/modules/([^/]+)/(.+\.ko)$", m.name)
            if g and m.isreg():
                rels.add(g.group(1))
                kos[g.group(2)] = hashlib.sha256(t.extractfile(m).read()).hexdigest()
    if len(rels) != 1:
        sys.exit(f"plan_repin: {a.modules} holds {len(rels)} module releases, not one")
    rel = rels.pop()

    out, seen = [], set()
    for line in open(a.plan).read().splitlines():
        w = line.split()
        if w[:1] == ["release"]:
            line = f"release {rel}"
        elif w[:1] == ["pin"] and len(w) == 3 and w[1] in pins:
            line = f"pin {w[1]} {pins[w[1]]}"
            seen.add(w[1])
        elif w[:1] == ["mod"]:
            if w[3] not in kos:
                sys.exit(f"plan_repin: {a.modules} has no {w[3]}")
            line = " ".join(f"sha256:{kos[w[3]]}" if x.startswith("sha256:") else x for x in w)
        if w[:2] == ["start", "menud"] and "menud" in a.start:
            continue                                # added once below
        out.append(line)
    if "menud" in a.start:
        last_pin = max((i for i, l in enumerate(out) if l.startswith(("release ", "pin "))), default=len(out) - 1)
        out.insert(last_pin + 1, "start menud")
    missing = sorted(set(pins) - seen)
    if missing:
        sys.exit(f"plan_repin: the plan has no pin {missing}")
    with open(a.out, "w") as f:
        f.write("\n".join(out) + "\n")
    print(f"plan_repin: release {rel}, {sum(1 for l in out if l.startswith('mod '))} module lines -> {a.out}")


if __name__ == "__main__":
    main()
