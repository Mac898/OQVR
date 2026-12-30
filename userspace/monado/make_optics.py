#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the optics file (schema oqvr-optics-1) for Monado's quest2 driver.

    make_optics.py --screen-offset screen_offset.json [--uniformity uniformity.json] [--ipd-codes MIN,MID,MAX]
                   --out optics.json

The lens model comes from lens-profile.json beside this script (--profile to use another): default values, to be
tuned per headset. The per-unit part comes from the headset's own screen_offset.json: the decenter of each eye at
the three IPD detents and, if present, the Offset_Left/Offset_Right lens offset. --ipd-codes are the IPD sensor's
readings at the three detents; without them the driver uses the middle detent.
--uniformity is the headset's measured white: a correction to D65 goes into the file (white_point), which the driver
applies only when asked to. A file that does not make sense is left out with a line that says why.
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


# The white-point correction. The factory measured the colour of grey pictures at several levels, and of the primaries.
# The factors that turn each grey into D65 are at most 1, so that nothing clips, and change with the level: a quadratic
# in the level for each colour. Outside these limits the file is not taken for a measurement of this panel, and a
# picture corrected with it could be tinted or dark.
D65 = (0.3127, 0.3290)
WHITE_XY_MAX = 0.05         # from D65, each of x and y
WHITE_SUM_MAX = 0.10        # the primaries' light together against white's
WHITE_GAIN_MIN = 0.55       # of the light of any colour
WHITE_LEAK = 8.0            # times black's light: below, what leaks through the panel sets the colour
WHITE_LEVELS_MIN = 3
PANEL_GAMMA = 2.2


class NoWhite(Exception):
    pass


def solve3(m, v):
    """x of m x = v (Cramer's rule)."""
    def det(a):
        return (a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]))
    d = det(m)
    if abs(d) < 1e-12:
        raise NoWhite("its values have no solution")
    return [det([[v[i] if j == k else m[i][j] for j in range(3)] for i in range(3)]) / d for k in range(3)]


def quadratic(xs, ys, weights=None):
    """a, b, c of the least-squares a + b x + c x^2."""
    ws = weights or [1.0] * len(xs)
    s = [sum(w * x ** n for w, x in zip(ws, xs)) for n in range(5)]
    return solve3([[s[i + j] for j in range(3)] for i in range(3)],
                  [sum(w * y * x ** i for w, x, y in zip(ws, xs, ys)) for i in range(3)])


def at(k, x):
    return k[0] + x * (k[1] + x * k[2])


def centre(uni, name):
    """The light (CIE XYZ) of a picture in the middle of the lenses, both eyes' mean."""
    try:
        s = min(uni[name], key=lambda e: abs(e["XY"][0] - 0.5) + abs(e["XY"][1] - 0.5))
        out = [0.0, 0.0, 0.0]
        for eye in ("L_xyY", "R_xyY"):
            x, y, lum = (float(v) for v in s[eye])
            if not (0.0 < x < 1.0 and 0.0 < y < 1.0 and 0.0 <= lum < 1e5):
                raise NoWhite(f"{name} is not a colour")
            for i, v in enumerate((x * lum / y, lum, (1.0 - x - y) * lum / y)):
                out[i] += v / 2
        return out
    except (KeyError, IndexError, TypeError, ValueError, ZeroDivisionError):
        raise NoWhite(f"{name} is missing or not a list of samples") from None


def white_point(uni):
    """The correction, three numbers for each of red, green and blue: "encoded" for the values a display takes, "linear"
    for light, over the square root of it."""
    if not isinstance(uni, dict):
        raise NoWhite("not an object")
    black = centre(uni, "W000")
    prim = [[v - b for v, b in zip(centre(uni, n), black)] for n in ("R255", "G255", "B255")]
    full = [v - b for v, b in zip(centre(uni, "W255"), black)]
    for i in range(3):
        if not full[i] > 0.0 or abs(sum(p[i] for p in prim) / full[i] - 1.0) > WHITE_SUM_MAX:
            raise NoWhite("the primaries do not add up to white")
    to_xyz = [[prim[c][i] for c in range(3)] for i in range(3)]
    want = solve3(to_xyz, [D65[0] / D65[1], 1.0, (1.0 - D65[0] - D65[1]) / D65[1]])
    levels, gains = [], []
    for name in sorted(k for k in uni if len(k) == 4 and k[0] == "W" and k[1:].isdigit() and 0 < int(k[1:]) <= 255):
        light = centre(uni, name)
        if light[1] < WHITE_LEAK * black[1]:
            continue
        v = [a - b for a, b in zip(light, black)]
        if any(abs(v[i] / sum(v) - D65[i]) > WHITE_XY_MAX for i in range(2)):
            raise NoWhite(f"{name} is more than {WHITE_XY_MAX} from D65")
        have = solve3(to_xyz, v)
        if min(have) <= 0.0 or min(want) <= 0.0:
            raise NoWhite(f"{name} is outside the panel's colours")
        g = [w / h for w, h in zip(want, have)]
        levels.append(int(name[1:]) / 255.0)
        gains.append([x / max(g) for x in g])
    if len(levels) < WHITE_LEVELS_MIN:
        raise NoWhite(f"{len(levels)} usable levels, not {WHITE_LEVELS_MIN} or more")
    # Below the darkest usable level its own factors.
    levels.insert(0, 0.0)
    gains.insert(0, gains[0])
    out = {"encoded": [], "linear": []}
    steps = [i / 64 for i in range(65)]
    for c in range(3):
        enc = quadratic(levels, [g[c] ** (1.0 / PANEL_GAMMA) for g in gains])
        f = [at(enc, e) for e in steps]
        if min(f) < WHITE_GAIN_MIN ** (1.0 / PANEL_GAMMA) or max(f) > 1.02:
            raise NoWhite(f"a factor of {min(f):.2f} to {max(f):.2f}")
        lin = [srgb_light(e) for e in steps[1:]]
        out["encoded"] += [round(v, 5) for v in enc]
        # Weighted by what an error does to the encoded value.
        out["linear"] += [round(v, 5) for v in quadratic(
            [x ** 0.5 for x in lin], [srgb_light(e * k) / x for e, k, x in zip(steps[1:], f[1:], lin)],
            [e * e for e in steps[1:]])]
    return out


def srgb_light(e):
    return e / 12.92 if e <= 0.04045 else ((e + 0.055) / 1.055) ** 2.4


def main():
    ap = argparse.ArgumentParser(description="Write the optics file for Monado's quest2 driver.")
    ap.add_argument("--screen-offset", required=True, help="the headset's screen_offset.json")
    ap.add_argument("--ipd-codes", help="IPD sensor readings at the min,mid,max detents")
    ap.add_argument("--uniformity", help="the headset's uniformity.json, for the white-point correction")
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
    out = build(profile, offs, codes)
    if a.uniformity is not None:
        try:
            with open(a.uniformity) as f:
                out["white_point"] = white_point(json.load(f))
        except Exception as e:                          # whatever a damaged file raises: the lobby needs the rest
            print(f"make_optics: no white-point correction: {type(e).__name__}: {e}")
    body = (json.dumps(out, indent=2, sort_keys=True) + "\n").encode()
    with open(a.out, "wb") as f:
        f.write(body)
    print(f"{a.out}: {len(body)} bytes")


if __name__ == "__main__":
    main()
