#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Holds every register that the USB controller's drivers name against the range that the hollywood device trees map for
it. A register beyond the range is a fault in the kernel, and some are only used at SuperSpeed. Needs cpp and dtc.

    regs.py KSRC
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "cold-volts"))
import test as cold_volts  # noqa: E402

GLUE = "/soc@0/usb@a6f8800"
CORE = GLUE + "/usb@a600000"
USES = (r"dwc3_(?:read|write)l\(\s*[^,()]+,\s*(DWC3_\w+)(\()?", r"dwc->regs \+ (DWC3_\w+)(\()?", r"dump_register\w*\(([A-Z]\w+)(\()?")
GLUE_USES = (r"dwc3_qcom_(?:set|clr)bits\(\s*qcom->qscratch_base,\s*(QSCRATCH_\w+)()", r"qscratch_base \+ (QSCRATCH_\w+)()")


def offsets(defines, texts, uses):
    """{register: its offset}, with the last endpoint's for a register that each endpoint has"""
    names = {(n if n.startswith(("DWC3_", "QSCRATCH_")) else "DWC3_" + n, bool(a)) for t in texts for u in uses for n, a in re.findall(u, t)}
    lines = re.findall(r"^#define\s+(?:DWC3|QSCRATCH)_\w+(?:\(\w+\))?[ \t]+[^\\\n]+$", defines, re.M)
    arg = {True: lambda n: "(31)" if n.startswith("DWC3_DEP") else "(0)", False: lambda n: ""}
    ask = [f'@"{n}" {n}{arg[a](n)}' for n, a in sorted(names)]
    out = subprocess.run(["cpp", "-P", "-undef"], input="\n".join(lines + ask) + "\n", capture_output=True, text=True, check=True).stdout
    found = {}
    for n, expr in re.findall(r'^@\s*"(\w+)" (.*)$', out, re.M):
        if re.fullmatch(r"[0-9a-fA-Fx()+*\s]+", expr):
            found[n] = eval(expr)
    return found, [n for n, _ in names if n not in found]


def size(node):
    return int(node["reg"].strip("<>").split()[-1], 0)


def beyond(regs, end):
    return sorted(n for n, o in regs.items() if o + 4 > end)


def main():
    src = Path(sys.argv[1])
    usb = src / "drivers/usb/dwc3"
    glue = (usb / "dwc3-qcom-legacy.c").read_text()
    core, odd = offsets((usb / "core.h").read_text(), [(usb / f).read_text() for f in ("core.c", "gadget.c", "ep0.c", "drd.c", "debugfs.c")] + [glue], USES)
    wrap, odd2 = offsets(glue, [glue], GLUE_USES)
    bad = [f"no offset found for {n}" for n in odd + odd2]
    # The check itself: sm8250.dtsi's own size leaves out the register that is only used at SuperSpeed
    if beyond(core, 0xcd00) != ["DWC3_LLUCTL"] or not wrap:
        bad.append(f"beyond 0xcd00: {beyond(core, 0xcd00)}, {len(wrap)} registers of the wrapper")
    with tempfile.TemporaryDirectory() as d:
        for t in cold_volts.TREES:
            nodes = cold_volts.tree(src, f"sm8250-oculus-hollywood{t}.dts", Path(d))
            for path, regs in ((CORE, core), (GLUE, wrap)):
                end = size(nodes[path])
                bad += [f"hollywood{t} {path}: {n} at {regs[n]:#x} is beyond the {end:#x} bytes mapped" for n in beyond(regs, end)]
    print("\n".join(f"FAIL {b}" for b in bad) or f"ok {len(core)} registers of the controller, {len(wrap)} of its wrapper")
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main())
