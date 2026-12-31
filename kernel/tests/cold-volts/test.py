#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Compiles the hollywood trees of a kernel tree with the series applied and holds each regulator's voltages against the
steps in its driver. With a voltage between two steps the regulator core refuses the regulator, and the PMIC's whole
driver fails with it: the display and other supplies are missing then.

    test.py KSRC
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools"))
import dtb_delta  # noqa: E402

TREES = ("", "-cold", "-cold-shell")


def rpmh_steps(text):
    """{(PMIC's compatible, node name): the voltages of its regulator} from qcom-rpmh-regulator.c."""
    hw = {}
    for name, body in re.findall(r"rpmh_vreg_hw_data (\w+) = \{(.*?)\n\};", text, re.S):
        hw[name] = {int(lo) + i * int(step) for lo, a, b, step in
                    re.findall(r"REGULATOR_LINEAR_RANGE\(\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+)\)", body)
                    for i in range(int(b) - int(a) + 1)}
    data = {n: re.findall(r'RPMH_VREG\("(\w+)",\s*"[^"]*",\s*&(\w+)', body) for n, body in
            re.findall(r"rpmh_vreg_init_data (\w+)\[\] = \{(.*?)\n\};", text, re.S)}
    return {(c, node): hw[h] for c, d in re.findall(r'\.compatible = "([^"]+)",\s*\.data = (\w+)', text)
            for node, h in data.get(d, ())}


def lcdb_steps(text):
    lo, hi = (int(re.search(rf"#define {n}\s+(\d+)", text).group(1)) for n in ("LCDB_VOUT_MIN_100MV_UV", "LCDB_VOUT_MIN_50MV_UV"))
    return set(range(lo, hi, 100000)) | set(range(hi, 6000001, 50000))


def tree(src, name, tmp):
    d = src / "arch/arm64/boot/dts/qcom"
    pre = subprocess.run(["cpp", "-nostdinc", "-undef", "-D__DTS__", "-x", "assembler-with-cpp", "-I", str(d), "-I", str(src / "include"),
                          str(d / name)], capture_output=True, check=True).stdout
    out = tmp / "t.dtb"
    subprocess.run(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", str(out)], input=pre, check=True)
    return dtb_delta.parse(dtb_delta.decompile(str(out)))


def uV(node, which):
    v = node.get(f"regulator-{which}-microvolt")
    return None if v is None else int(v.strip("<>"), 0)


def problems(nodes, rpmh, lcdb):
    """(how many regulators with a voltage, [what is wrong])"""
    n, bad = 0, []
    for path, node in nodes.items():
        lo, hi = uV(node, "min"), uV(node, "max")
        if lo is None and hi is None:
            continue
        n += 1
        if lo is None or hi is None or lo > hi:
            bad.append(f"{path}: {lo} to {hi} uV")
            continue
        if '"regulator-fixed"' in node.get("compatible", ""):
            if lo != hi:
                bad.append(f"{path}: a fixed regulator with {lo} to {hi} uV")
            continue
        parent, _, name = path.rpartition("/")
        of = re.findall(r'"([^"]+)"', nodes.get(parent, {}).get("compatible", ""))
        steps = lcdb if "qcom,pm8150l-lcdb" in of else next((rpmh[c, name] for c in of if (c, name) in rpmh), None)
        if not steps:
            bad.append(f"{path}: no driver known here for it")
        elif not any(lo <= s <= hi for s in steps):
            near = sorted(steps, key=lambda s: abs(s - lo))[:2]
            bad.append(f"{path}: {lo} to {hi} uV is between two steps ({', '.join(map(str, sorted(near)))})")
    return n, bad


def main():
    src = Path(sys.argv[1])
    rpmh = rpmh_steps((src / "drivers/regulator/qcom-rpmh-regulator.c").read_text())
    lcdb = lcdb_steps((src / "drivers/regulator/qcom-lcdb-regulator.c").read_text())
    failed = 0
    with tempfile.TemporaryDirectory() as d:
        for t in TREES:
            name = f"sm8250-oculus-hollywood{t}.dts"
            nodes = tree(src, name, Path(d))
            n, bad = problems(nodes, rpmh, lcdb)
            if n < 15:
                bad.append(f"only {n} regulators with a voltage found")
            if t == "-cold":                    # the check itself: 3.328 V, between two steps of BOB, is found
                bob = next(v for p, v in nodes.items() if p.endswith("/bob"))
                was = dict(bob)
                bob["regulator-min-microvolt"] = bob["regulator-max-microvolt"] = "<3328000>"
                if len(problems(nodes, rpmh, lcdb)[1]) != len(bad) + 1:
                    bad.append("a voltage between two steps is not found")
                bob.update(was)
            failed += bool(bad)
            print("\n".join(f"FAIL {name}: {b}" for b in bad) or f"ok {name}: {n} regulators")
    print(f"cold-volts: {len(TREES)} trees, {failed} failed")
    return failed != 0


if __name__ == "__main__":
    sys.exit(main())
