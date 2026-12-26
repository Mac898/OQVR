#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""plan_repin.py: the bring-up plan for one build: bringup.plan pinned to a modules tarball.

    initramfs/plan_repin.py bringup.plan modules.tar.gz OUT

bringup.plan holds no value a build makes: it lists the modules in load order with their parameters and
preconditions, the gates and the pins that are not hashes. This writes the plan stage 1 reads, with
  - `release REL`: the one kernel release of the modules tarball (kernel/build.sh's tree packed as
    `lib/modules/<release>/...`);
  - `sha256:HEX` after each `mod` line's path: that .ko's sha256 in the tarball (a module the plan names but the
    tarball lacks is an error).
The release line goes before the plan's first line that is not a comment. Use the modules tarball of the kernel you
boot; a plan that already carries a release or a module sha256 is refused (those values come from the build, never
from a file).
The kernel command line's firmware_class.path names the release too: apk/boot.py fills it in from the kernel it packages.
"""
import argparse
import hashlib
import re
import sys
import tarfile


class Bad(Exception):
    pass


def module_hashes(path):
    """(release, {path under lib/modules/<release>/: sha256}) of a modules tarball holding one release."""
    kos, rels = {}, set()
    with tarfile.open(path, "r:*") as t:
        for m in t:
            g = re.match(r"^(?:\./)?lib/modules/([^/]+)/(.+\.ko)$", m.name)
            if g and m.isreg():
                rels.add(g.group(1))
                kos[g.group(2)] = hashlib.sha256(t.extractfile(m).read()).hexdigest()
    if len(rels) != 1:
        raise Bad(f"{path} holds {len(rels)} module releases, not one")
    return rels.pop(), kos


def repin(text, rel, kos):
    """The plan text pinned to release rel and the module hashes kos."""
    out, head = [], None
    for line in text.splitlines():
        w = line.split()
        if w[:1] == ["release"]:
            raise Bad(f"the plan carries a build's value ({line[:60]}); use the generated plan, which has none")
        if w[:1] == ["mod"]:
            if len(w) < 4 or any(x.startswith("sha256:") for x in w):
                raise Bad(f"mod line {' '.join(w[:3])}: not GROUP LABEL PATH [ARGS], or it carries a sha256")
            if w[3] not in kos:
                raise Bad(f"the modules tarball has no {w[3]}")
            line = " ".join(w[:4] + [f"sha256:{kos[w[3]]}"] + w[4:])
        if head is None and w and not w[0].startswith("#"):
            head = len(out)
        out.append(line)
    if head is None:
        raise Bad("the plan is empty")
    out.insert(head, f"release {rel}")
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("plan")
    ap.add_argument("modules")
    ap.add_argument("out")
    a = ap.parse_args()
    try:
        rel, kos = module_hashes(a.modules)
        text = repin(open(a.plan).read(), rel, kos)
    except Bad as e:
        sys.exit(f"plan_repin: {e}")
    with open(a.out, "w") as f:
        f.write(text)
    n = sum(1 for l in text.splitlines() if l.startswith("mod "))
    print(f"plan_repin: release {rel}, {n} module lines -> {a.out}")


if __name__ == "__main__":
    main()
