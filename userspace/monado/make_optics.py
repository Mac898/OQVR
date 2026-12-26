#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the optics file (schema oqvr-optics-1) for Monado's quest2 driver.

    make_optics.py --screen-offset screen_offset.json [--ipd-codes MIN,MID,MAX] --out optics.json

The lens model comes from lens-profile.json beside this script (--profile to use another): default values, to be
tuned per headset. The per-unit part comes from the headset's own screen_offset.json: the decenter of each eye at
the three IPD detents and, if present, the Offset_Left/Offset_Right lens offset. --ipd-codes are the IPD sensor's
readings at the three detents; without them the driver uses the middle detent.
"""
import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def fail(msg):
    print(f"make_optics: error: {msg}", file=sys.stderr)
    sys.exit(1)


def num(v, what):
    if not isinstance(v, (int, float)) or isinstance(v, bool):
        fail(f"{what} is not a number ({'missing' if v is None else type(v).__name__})")
    return float(v)


def nums(v, n, what):
    if not isinstance(v, list) or len(v) != n:
        got = f"{len(v)} items" if isinstance(v, list) else ("missing" if v is None else type(v).__name__)
        fail(f"{what} is not {n} numbers ({got})")
    return [num(x, what) for x in v]


def check_profile(p):
    panel, lens = p.get("panel", {}), p.get("lens", {})
    for k in ("w", "h", "eye_rows"):
        if not isinstance(panel.get(k), int):
            fail(f"profile panel.{k} is not an integer")
    num(panel.get("pixel_pitch_m"), "profile panel.pixel_pitch_m")
    num(lens.get("metres_per_tan"), "profile lens.metres_per_tan")
    num(lens.get("radius"), "profile lens.radius")
    nums(lens.get("curve"), 11, "profile lens.curve")
    nums(lens.get("chroma"), 3, "profile lens.chroma")
    nums(lens.get("eye_center_m"), 2, "profile lens.eye_center_m")
    if not isinstance(lens.get("y_up"), bool):
        fail("profile lens.y_up is not true or false")
    nums(p.get("decenter", {}).get("to_m"), 2, "profile decenter.to_m")
    num(p.get("fov_limit_deg"), "profile fov_limit_deg")


def build(profile, offs, ipd_codes):
    detents = {}
    for name in ("min", "mid", "max"):
        o = offs.get(f"ipd_{name}")
        if not isinstance(o, dict):
            fail(f"screen_offset has no ipd_{name}")
        detents[name] = {
            "ipd_mm": num(o.get("ipd"), f"ipd_{name}.ipd"),
            "left": nums(o.get("left_decenter"), 2, f"ipd_{name}.left_decenter"),
            "right": nums(o.get("right_decenter"), 2, f"ipd_{name}.right_decenter"),
        }
    out = dict(profile)
    out["schema"] = "oqvr-optics-1"
    out["decenter"] = dict(profile["decenter"], **detents)
    if ipd_codes is not None:
        out["ipd_sensor"] = {"codes": ipd_codes}
    ol, orr = offs.get("Offset_Left"), offs.get("Offset_Right")
    if isinstance(ol, dict) and isinstance(orr, dict):
        out["lens_offset_px"] = {
            "left": [num(ol.get("La"), "La"), num(ol.get("Lb"), "Lb")],
            "right": [num(orr.get("Ra"), "Ra"), num(orr.get("Rb"), "Rb")],
        }
    return out


def main():
    ap = argparse.ArgumentParser(description="Write the optics file for Monado's quest2 driver.")
    ap.add_argument("--screen-offset", required=True, help="the headset's screen_offset.json")
    ap.add_argument("--ipd-codes", help="IPD sensor readings at the min,mid,max detents")
    ap.add_argument("--profile", default=os.path.join(HERE, "lens-profile.json"), help="the lens profile")
    ap.add_argument("--out", required=True, help="the optics file to write")
    a = ap.parse_args()
    codes = None
    if a.ipd_codes is not None:
        try:
            codes = [float(x) for x in a.ipd_codes.split(",")]
        except ValueError:
            fail("--ipd-codes is not three numbers")
        if len(codes) != 3 or not codes[0] < codes[1] < codes[2]:
            fail(f"--ipd-codes must be three ascending numbers (got {','.join(f'{c:g}' for c in codes)})")
    try:
        with open(a.profile) as f:
            profile = json.load(f)
        with open(a.screen_offset) as f:
            offs = json.load(f)
    except (OSError, ValueError) as e:
        fail(str(e))
    check_profile(profile)
    body = (json.dumps(build(profile, offs, codes), indent=2, sort_keys=True) + "\n").encode()
    with open(a.out, "wb") as f:
        f.write(body)
    print(f"{a.out}: {len(body)} bytes")


if __name__ == "__main__":
    main()
