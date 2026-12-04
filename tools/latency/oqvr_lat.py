#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Stream latency through the lens: a camera at the headset's lens (a webcam, or a camera through an HDMI capture
card) reads the timecode strip that oqvr-xrtest --timecode draws on the PC (userspace/monado/xrtest/
oqvr_timecode.h), and every camera frame becomes one latency sample: the PC's CLOCK_MONOTONIC when the camera row
saw the strip, minus the PC's CLOCK_MONOTONIC when the frame that strip shows was submitted (xrEndFrame returned).
The same quantity on any headset client that the same PC server streams to (the WiVRn client under Linux, or
WiVRn's Android client on stock Android), with the same camera and placement.

  Camera options (align, capture): --device /dev/videoN [--format YUYV|MJPG|GREY] [--size WxH] [--fps N]
  [--source-fps F] (the camera's own frame rate behind a capture card, its HDMI signal; 0 for a webcam).

    oqvr_lat.py align ...  [--seconds S]
        Once a second one line: the strip found or not, its place, tilt and slot size, contrast, dark level, how far
        apart the cells are (focus), the share of samples that would decode, the card's frame rate and repeats, and
        what to change. Works in the app's locate phase and in its normal phase. Writes nothing.
    oqvr_lat.py capture ... --seconds S --out DIR [--locate-timeout S]
        Finds the strip (the locate phase or the normal phase), then for every frame keeps only numbers: the
        kernel's buffer timestamp, the mean brightness of each of the 21 slots and whether the frame repeated the
        one before. Writes DIR/cam.csv and DIR/cam.json. No picture is ever written, kept after use or shown.
    oqvr_lat.py analyze --cam DIR --app APP.csv [--readout-ms R] [--exposure-ms E] [--offset-ms O] [--decoder model|
            legacy] [--window-ms W] [--slip auto|dup|fit|off] [--source-fps F] [--raw-stamps]
        Decodes every sample, matches it to the app's frame log, reads the camera's stamps as a line and removes a
        capture chain's slip, writes DIR/result.json and prints the summary.
    oqvr_lat.py compare RESULT_A.json RESULT_B.json | compare --a A1.json ... --b B1.json ...
        The difference B - A: of one run each (medians, means), or of several runs a side (per-run means, the
        run-to-run spread as the uncertainty).
    oqvr_lat.py selftest [--out DIR] [--quick]
        PC only, synthetic: a strobed 120 Hz panel, a rolling-shutter camera (directly, or behind a capture card
        with its own clock, stamp steps and repeats), blur, glare, a dim end and unevenly spaced cells, through
        the same locate / extract / decode / match code; checks the recovered latency against the simulated one
        and shows the first version's reading of the same frames.

Camera frames are personal data: frames stay in memory only for the moment they are reduced to numbers (MJPEG
decoded in memory); the strip is found in a running maximum and mean of the last seconds, held in memory and
dropped once the strip is found.
"""
import argparse
import csv
import ctypes
import fcntl
import hashlib
import json
import math
import mmap
import os
import re
import select
import sys
import time

import numpy as np

# ---- the strip (the same layout as oqvr_timecode.h) -------------------------------------------------------------
TC_BITS = 8
TC_SLOTS = 5 + 2 * TC_BITS
TC_SLOT_TAN = np.float32(0.0262)
TC_FILL = np.float32(0.7)
TC_HALF_H_TAN = np.float32(0.0437)
TC_MOD = 1 << TC_BITS
MARKERS = (0, 1, TC_SLOTS - 1)
SPACERS = (2, TC_SLOTS - 2)


def gray(f):
    c = f & (TC_MOD - 1)
    return c ^ (c >> 1)


def gray_to_bin(g):
    b = 0
    while g:
        b ^= g
        g >>= 1
    return b


def slot_lit(frame, locate):
    """Which slots are white for this frame (the reader's model of the strip)."""
    lit = [False] * TC_SLOTS
    for s in MARKERS:
        lit[s] = True
    g = gray(frame)
    for i in range(TC_BITS):
        bit = (g >> i) & 1
        lit[3 + 2 * i] = locate or bit == 1
        lit[4 + 2 * i] = locate or bit == 0
    return lit


def layout_rects(w, h, tl, tr, tu, td, frame, locate):
    """The same rectangles as q2tc_rects (float32 arithmetic, C rounding), for the cross-check with the C header."""
    f32 = np.float32
    w32, h32, tl, tr, tu, td = f32(w), f32(h), f32(tl), f32(tr), f32(tu), f32(td)
    x0 = f32(-0.5) * f32(TC_SLOTS) * TC_SLOT_TAN
    m = f32(0.5) * (f32(1.0) - TC_FILL) * TC_SLOT_TAN
    out = []

    def px(xa, xb, ya, yb, white):
        fx0 = w32 * (f32(xa) - tl) / (tr - tl)
        fx1 = w32 * (f32(xb) - tl) / (tr - tl)
        fy0 = h32 * (tu - f32(yb)) / (tu - td)
        fy1 = h32 * (tu - f32(ya)) / (tu - td)
        ix0, ix1 = int(fx0 + f32(0.5)), int(fx1 + f32(0.5))
        iy0, iy1 = int(fy0 + f32(0.5)), int(fy1 + f32(0.5))
        ix0, iy0 = max(ix0, 0), max(iy0, 0)
        ix1, iy1 = min(ix1, w), min(iy1, h)
        if ix1 > ix0 and iy1 > iy0:
            out.append((ix0, iy0, ix1 - ix0, iy1 - iy0, white))

    S, H = TC_SLOT_TAN, TC_HALF_H_TAN
    px(x0 - S, x0 + f32(TC_SLOTS + 1) * S, -H - S, H + S, 0)
    px(x0 + m, x0 + f32(2) * S - m, -H, H, 1)
    g = gray(frame)
    for i in range(TC_BITS):
        bit = (g >> i) & 1
        for k in range(2):
            s = 3 + 2 * i + k
            if not locate and (bit if k else not bit):
                continue
            px(x0 + f32(s) * S + m, x0 + f32(s + 1) * S - m, -H, H, 1)
    px(x0 + f32(TC_SLOTS - 1) * S + m, x0 + f32(TC_SLOTS) * S - m, -H, H, 1)
    return out


# ---- locate and extract ------------------------------------------------------------------------------------------
class LocateError(Exception):
    pass


# The sampling mask of a slot: the middle CORE_AX of the slot's local pitch along the axis (each side: +-CORE_AX)
# and +-CORE_H of the strip's half height across it, away from the blur at the cells' edges.
CORE_AX, CORE_H = 0.15, 0.4


def locate(img, refine=True, core=CORE_AX, core_h=CORE_H, toggle=None, debug=None):
    """Find the strip in a picture with every cell lit: the locate phase, or the running maximum over a few seconds
    of the normal phase (every cell is lit at some point within 256 frames). With toggle (the running maximum minus
    the running mean: only the bit cells change, a still scene does not) the strip is found by its bit cells, so
    a bright scene around it does not matter. Returns the geometry (numbers only): the axis, the slots' centres
    (registered on the picture's own profile when refine), the sampling masks as flat pixel indices, the white
    level of every slot and the dark level beside it, the strip's row as a fraction of the height and its angle.
    debug: a dict that collects the intermediate numbers (extents, scale, the two orientations' slot values)."""
    img = np.asarray(img, dtype=np.float32)
    hgt, wid = img.shape
    src = img if toggle is None else np.asarray(toggle, dtype=np.float32)
    bg = float(np.median(src))
    peak = float(np.percentile(src, 99.9))
    if peak - bg < 20:
        raise LocateError("no bright strip (peak %.0f over a background of %.0f)" % (peak, bg))
    thr = bg + 0.35 * (peak - bg)
    ys, xs = np.nonzero(src > thr)
    if len(xs) < 40:
        raise LocateError("too few bright pixels (%d)" % len(xs))
    pts = np.stack([xs, ys], axis=1).astype(np.float64)
    # Robust centre and axis: twice, keeping the points near the first estimate's band.
    for _ in range(2):
        c = np.median(pts, axis=0)
        cov = np.cov((pts - c).T)
        evals, evecs = np.linalg.eigh(cov)
        u = evecs[:, 1]
        if u[0] < 0:
            u = -u
        n = np.array([-u[1], u[0]])
        a = (pts - c) @ u
        b = (pts - c) @ n
        bw = np.percentile(np.abs(b), 95) * 1.5 + 2
        keep = np.abs(b) <= bw
        pts = pts[keep]
    a = (pts - c) @ u
    b = (pts - c) @ n
    e0, e1 = np.percentile(a, 0.2), np.percentile(a, 99.8)
    if toggle is not None:
        # the bit cells' run along the axis: bins of half a slot (the slot from the strip's height), all occupied
        # between the first and the last cell; stray changing pixels beyond an empty slot are not part of it
        slot_guess = (np.percentile(b, 99) - np.percentile(b, 1)) / 2 / (float(TC_HALF_H_TAN) / float(TC_SLOT_TAN))
        bw = max(slot_guess / 2, 1.0)
        lo_a = float(np.median(a))
        ib = np.floor((a - lo_a) / bw).astype(np.int64)
        occ = set(ib.tolist())
        i0 = i1 = 0
        while (i0 - 1) in occ or (i0 - 2) in occ:
            i0 -= 1
        while (i1 + 1) in occ or (i1 + 2) in occ:
            i1 += 1
        keep = (ib >= i0) & (ib <= i1)
        e0, e1 = np.percentile(a[keep], 0.2), np.percentile(a[keep], 99.8)
    S = float(TC_SLOT_TAN)
    # the bright extent: every cell (slot 0's start to slot 20's end), or the bit cells only (slot 3 to slot 18)
    span_tan = (TC_SLOTS - (1 - TC_FILL)) * TC_SLOT_TAN if toggle is None else \
        (2 * TC_BITS - (1 - TC_FILL)) * TC_SLOT_TAN
    k = (e1 - e0) / float(span_tan)  # pixels per tangent unit along the axis
    bc = float(np.median(b))
    hh = (np.percentile(b, 99) - np.percentile(b, 1)) / 2
    if hh < 2 or k * TC_SLOT_TAN < 4:
        raise LocateError("strip too small (slot %.1f px, half height %.1f px): move the camera closer" %
                          (k * TC_SLOT_TAN, hh))
    yy, xx = np.mgrid[0:hgt, 0:wid]
    pa = (xx - c[0]) * u[0] + (yy - c[1]) * u[1]
    pb = (xx - c[0]) * n[0] + (yy - c[1]) * n[1]
    m = 0.5 * (1 - float(TC_FILL)) * S
    # Through a lens from off its axis a blurred ghost of the strip can lie beside it, as bright as the strip
    # (the rig, 2026-11-30): the bright pixels' band is then wider than the strip and its middle lies in the ghost,
    # where the cells do not separate. Take the band of the strip's own height in which the cells separate best
    # (the profile along the axis, high-passed over one slot), searched within the bright band.
    slot_px = float(k * S)
    hh_true = slot_px * float(TC_HALF_H_TAN) / float(TC_SLOT_TAN)
    if hh > 1.3 * hh_true and slot_px >= 6:
        na = np.rint(pa).astype(np.int64)
        inr = (pa >= e0) & (pa <= e1)
        win = max(int(round(slot_px)), 3)
        best_b, best_mod = None, -1.0
        for cand in np.arange(bc - hh, bc + hh + 1e-6, max(hh_true / 6, 1.0)):
            sel = inr & (np.abs(pb - cand) <= 0.5 * hh_true)
            if sel.sum() < 4 * win:
                continue
            ia = na[sel] - int(math.floor(e0))
            prof = np.bincount(ia, weights=img[sel], minlength=ia.max() + 1) / np.maximum(np.bincount(ia, minlength=ia.max() + 1), 1)
            mod = float(np.std(prof - np.convolve(prof, np.ones(win) / win, "same")))
            if mod > best_mod:
                best_b, best_mod = float(cand), mod
        if best_b is not None:
            bc, hh = best_b, hh_true
            # the ghost is also longer than the strip: the bright extent again, inside the band only
            if toggle is None:
                for _ in range(2):
                    sel = (np.abs(pb - bc) <= 0.5 * hh) & (src > thr)
                    if sel.sum() < 40:
                        break
                    e0, e1 = np.percentile(pa[sel], 0.5), np.percentile(pa[sel], 99.5)
                    k = (e1 - e0) / float(span_tan)
                    hh = float(k * S) * float(TC_HALF_H_TAN) / float(TC_SLOT_TAN)
    ends = None
    if debug is not None:
        debug.update(e0=float(e0), e1=float(e1), k_slot=float(k * S), c=c.tolist(), u=u.tolist(), bc=bc, hh=float(hh))
    if toggle is not None:
        ends = marker_ends(img, pa, pb, bc, hh, e0, e1, S * k)
        if ends is not None:
            k = (ends[1] - ends[0]) / float((TC_SLOTS - (1 - TC_FILL)) * TC_SLOT_TAN)
        if debug is not None:
            debug.update(ends=ends, k2_slot=float(k * S))
    best = None
    for flip in (1, -1):
        if toggle is None:
            a0, a1 = e0, e1
        elif ends is not None:
            a0, a1 = ends
        elif flip == 1:
            a0, a1 = e0 - 3 * S * k, e1 + 2 * S * k
        else:
            a0, a1 = e0 - 2 * S * k, e1 + 3 * S * k
        idx = []
        for s in range(TC_SLOTS):
            centre_tan = (s + 0.5) * S - m  # from the bright extent's start
            ca = a0 + centre_tan * k if flip == 1 else a1 - centre_tan * k
            sel = (np.abs(pa - ca) <= 0.22 * S * k) & (np.abs(pb - bc) <= 0.45 * hh)
            idx.append(np.flatnonzero(sel))
        if any(len(i) == 0 for i in idx):
            continue
        vals = np.array([img.ravel()[i].mean() for i in idx])
        dark = vals[list(SPACERS)].mean()
        lit = np.delete(vals, list(SPACERS))
        score = lit.min() - dark
        if debug is not None:
            debug.setdefault("flips", []).append((flip, float(a0), float(a1), [round(float(v)) for v in vals]))
        if best is None or score > best[0]:
            best = (score, flip, idx, vals, dark, a0, a1)
    if best is None:
        raise LocateError("the strip runs off the picture")
    score, flip, idx, vals, dark, a0, a1 = best
    white = np.delete(vals, list(SPACERS))
    if score < 0.35 * (white.mean() - dark):
        raise LocateError("not the locate pattern (weakest lit slot %.0f over the dark slots %.0f)" %
                          (white.min(), dark))
    angle = math.degrees(math.atan2(u[1], u[0])) + (0 if flip == 1 else 180)
    slot = float(TC_SLOT_TAN) * k
    lin = np.array([(a0 + ((s + 0.5) * float(TC_SLOT_TAN) - m) * k) if flip == 1 else
                    (a1 - ((s + 0.5) * float(TC_SLOT_TAN) - m) * k) for s in range(TC_SLOTS)])
    reg = {"method": "linear"}
    pos = lin
    if refine:
        pos, reg = register(img, pa, pb, bc, hh, lin, slot)
    pitch = np.abs(np.gradient(pos))
    flat = img.ravel()
    idx, dark_idx, bcs = [], [], []
    for s in range(TC_SLOTS):
        col = np.abs(pa - pos[s]) <= core * pitch[s]
        # the cell's own middle across the strip (a strip bent by the lens is not one straight band)
        band = col & (np.abs(pb - bc) <= 1.2 * hh)
        wts = np.clip(flat[np.flatnonzero(band)] - dark, 0, None)
        bcs.append(float(np.sum(pb.ravel()[np.flatnonzero(band)] * wts) / wts.sum()) if wts.sum() > 0 and
                   s not in SPACERS else bc)
        sel = col & (np.abs(pb - bcs[-1]) <= core_h * hh)
        if not sel.any():
            raise LocateError("the strip runs off the picture")
        idx.append(np.flatnonzero(sel))
        # the black backing above and below the cell: this slot's own dark level (glare, bleed into the backing)
        bk = col & (np.abs(pb - bcs[-1]) >= hh + 0.3 * slot) & (np.abs(pb - bcs[-1]) <= hh + 0.8 * slot)
        dark_idx.append(np.flatnonzero(bk))
    vals = np.array([flat[i].mean() for i in idx])
    dark_slots = [float(flat[i].mean()) if len(i) else float(dark) for i in dark_idx]
    dark = float(vals[list(SPACERS)].mean())
    return {
        "width": wid, "height": hgt, "flip": flip,
        "centre": [float(c[0]), float(c[1])], "axis": [float(u[0]), float(u[1])],
        "px_per_tan": float(k), "slot_px": slot, "half_height_px": float(hh),
        "angle_deg": float(angle), "row_frac": float((c[1] + bc * n[1]) / hgt),
        "slot_pixels": [int(len(i)) for i in idx], "white": [float(v) for v in vals], "dark": dark,
        "dark_slots": dark_slots, "registration": reg, "found_by": "toggle" if toggle is not None else "max",
        "slot_axis_px": [round(float(p), 2) for p in pos], "band_px": bc,
        "uneven_slots": float(np.max(np.abs(pos - lin)) / slot),
        "idx": idx,
    }


def marker_ends(img, pa, pb, bc, hh, e0, e1, slot, step=0.5):
    """Found by its bit cells (e0..e1 along the axis), the strip's full extent in the maximum picture: beyond each
    end of the bit cells a dark spacer, then a marker (bright), then the black backing. Returns (a0, a1), the outer
    edges of the two markers, or None."""
    lo, hi = e0 - 5 * slot, e1 + 5 * slot
    prof = profile(img, pa, pb, bc, hh, lo, hi, step)
    if prof is None:
        return None
    x = lo + np.arange(len(prof)) * step
    inner = prof[(x >= e0) & (x <= e1)]
    dark = float(np.percentile(prof[(x < e0) | (x > e1)], 10))
    thr = dark + 0.5 * (float(np.percentile(inner, 75)) - dark)
    out = []
    n = len(prof)
    for start, direction in ((e0, -1), (e1, 1)):
        i = int(round((start - lo) / step))
        # outward: past the bit cells and their short gaps to the spacer (a dark run of over 0.6 slot), along the
        # marker (bright) to its outer edge
        while True:
            while 0 <= i < n and prof[i] >= thr:
                i += direction
            j = i
            while 0 <= i < n and prof[i] < thr:
                i += direction
            if not (0 <= i < n) or abs(x[i] - start) > 4 * slot:
                return None
            if abs(i - j) * step >= 0.6 * slot:
                break
        while 0 <= i < n and prof[i] >= thr:
            i += direction
        if not (0 <= i < n):
            return None
        out.append(float(x[i] - direction * step))
    return out[0], out[1]


def profile(img, pa, pb, bc, hh, lo, hi, step=0.5):
    """The strip's brightness along its axis (mean over the middle of its height), in step-pixel bins from lo."""
    band = (np.abs(pb - bc) <= 0.45 * hh) & (pa >= lo) & (pa < hi)
    i = np.flatnonzero(band)
    b = ((pa.ravel()[i] - lo) / step).astype(np.int64)
    nb = int((hi - lo) / step) + 1
    s = np.bincount(b, weights=np.asarray(img, np.float64).ravel()[i], minlength=nb)
    c = np.bincount(b, minlength=nb)
    p = np.where(c > 0, s / np.maximum(c, 1), np.nan)
    good = ~np.isnan(p)
    if good.sum() < 4:
        return None
    return np.interp(np.arange(nb), np.flatnonzero(good), p[good])


def _bow(n):
    x = np.arange(n) / (n - 1.0)
    return 4 * x * (1 - x), 10.4 * x * (1 - x) * (x - 0.5)  # both 0 at the ends, peak about 1


def register(img, pa, pb, bc, hh, lin, slot, step=0.5):
    """The slots' centres along the axis from the locate picture itself: the linear spacing between the bright ends
    bent by a smooth curve (a shift and stretch, a bow and an S, in slots) chosen so that the cells' centres sit on
    the brightest and the gaps between cells (and the two spacers) on the darkest parts of the profile. A camera off
    the eye point sees the strip through the headset's lens unevenly spaced; masks placed by the linear rule then
    drift onto the neighbouring cell. Returns (positions, info)."""
    lo = float(min(lin[0], lin[-1]) - 2 * slot)
    hi = float(max(lin[0], lin[-1]) + 2 * slot)
    prof = profile(img, pa, pb, bc, hh, lo, hi, step)
    if prof is None:
        return lin, {"method": "linear", "why": "no profile"}
    # smooth over a fifth of a slot (the masks' own width) before sampling
    wbox = max(int(round(0.2 * slot / step)), 1)
    prof = np.convolve(prof, np.ones(wbox) / wbox, mode="same")
    sgn = 1.0 if lin[-1] > lin[0] else -1.0
    b2, b3 = _bow(TC_SLOTS)
    lit_slots = [s for s in range(TC_SLOTS) if s not in SPACERS]
    gap_after = [s for s in range(1, TC_SLOTS - 1) if s not in SPACERS and s + 1 not in SPACERS and s != 0]

    def place(p):
        sh, st, c2, c3 = p
        return lin[0] + sgn * slot * (sh + c2 * b2 + c3 * b3) + (lin - lin[0]) * (1 + st)

    def score(p):
        pos = place(p)
        at = lambda x: np.interp((x - lo) / step, np.arange(len(prof)), prof)  # noqa: E731
        cells = at(pos[lit_slots]).mean()
        gaps = at(0.5 * (pos[gap_after] + pos[[s + 1 for s in gap_after]])).mean()
        spac = at(pos[list(SPACERS)]).mean()
        return cells - 0.5 * (gaps + spac)

    p = [0.0, 0.0, 0.0, 0.0]
    best = score(p)
    base = best
    # a coarse joint search first (a bow fitted after a shift alone ends in the wrong valley), then finer steps
    for sh in np.arange(-0.6, 0.61, 0.1):
        for c2 in np.arange(-1.2, 1.21, 0.1):
            for c3 in np.arange(-1.2, 1.21, 0.1):
                sc = score([sh, 0.0, c2, c3])
                if sc > best:
                    best, p = sc, [sh, 0.0, c2, c3]
    spans = [0.1, 0.04, 0.1, 0.1]
    for rnd in range(4):
        for d in range(4):
            grid = np.linspace(-spans[d], spans[d], 25) / (2.0 ** rnd)
            for g in grid:
                q = list(p)
                q[d] = p[d] + g
                sc = score(q)
                if sc > best:
                    best, p = sc, q
    pos = place(p)
    return pos, {"method": "profile", "shift_slots": round(p[0], 3), "stretch": round(p[1], 4),
                 "bow_slots": round(p[2], 3), "s_slots": round(p[3], 3), "score": round(float(best), 2),
                 "score_linear": round(float(base), 2)}


def extract(geom, img):
    flat = np.asarray(img).ravel()
    return [float(flat[i].mean()) for i in geom["idx"]]


# ---- decode and match --------------------------------------------------------------------------------------------
LO, HI = 0.25, 0.75


def decode(vals, white, dark0, min_contrast=0.3):
    """vals: the 21 slot means of one sample; white: the slot means of the locate picture; dark0 its dark level.
    Returns (status, k, w): status 'ok' with k = frame counter mod 2^bits of the earlier frame shown and w the
    share of the next frame (0 when only one frame is in the sample); otherwise 'dark', 'weak', 'mixed', 'multi'."""
    v = np.asarray(vals, dtype=np.float64)
    wv = np.asarray(white, dtype=np.float64)
    dark = v[list(SPACERS)].mean()
    mark = v[list(MARKERS)].mean() - dark
    ref = wv[list(MARKERS)].mean() - dark0
    if ref <= 0 or mark < min_contrast * ref:
        return "dark", None, None
    bits, amb = [], []
    for i in range(TC_BITS):
        sb, sc = 3 + 2 * i, 4 + 2 * i
        b = max(v[sb] - dark, 0.0) / max(wv[sb] - dark0, 1e-6)
        c = max(v[sc] - dark, 0.0) / max(wv[sc] - dark0, 1e-6)
        if b + c < 0.5 * mark / ref:
            return "weak", None, None
        x = b / (b + c)
        if x >= HI:
            bits.append(1)
        elif x <= LO:
            bits.append(0)
        else:
            bits.append(0)
            amb.append((i, x))
    g = sum(bit << i for i, bit in enumerate(bits))
    if not amb:
        return "ok", gray_to_bin(g), 0.0
    if len(amb) > 1:
        return "multi", None, None
    j, x = amb[0]
    k0, k1 = gray_to_bin(g), gray_to_bin(g | (1 << j))
    if (k1 - k0) % TC_MOD == 1:
        return "ok", k0, x
    if (k0 - k1) % TC_MOD == 1:
        return "ok", k1, 1.0 - x
    return "mixed", None, None


# ---- the model decoder -------------------------------------------------------------------------------------------
# A camera off the eye point, through the headset's lens and a soft zoom lens, sees neighbouring cells bleed into
# each other (blur, and slot masks that drift off their cells where the spacing in the picture is not even). The
# per-bit thresholds above read such a slot as ambiguous. The model decoder instead compares all 21 slots at once
# with the pattern every candidate frame (or pair of consecutive frames) would give through a per-run linear model
# of the rig: slot s reads o_s + sum_j A[s, j] * lit_j over its neighbours j = s-2..s+2, fitted from the run's own
# confidently decoded samples. Candidates are the frames the app submitted in a time window before the sample (or all
# codes when there is no app log), so the high bits only have to agree, not be read on their own.
BAND = 2


def partner(s):
    """The complement cell of a bit cell (None for markers and spacers)."""
    if 3 <= s < 3 + 2 * TC_BITS:
        return s + 1 if (s - 3) % 2 == 0 else s - 1
    return None


def neighbours(s):
    """The cells a slot's reading is fitted on: its own and the bit cells within BAND, nearest first, leaving out a
    cell whose complement is already in (a bit's two cells always add up to one lit cell in a single frame, so the
    second would only repeat the constant), and the markers and spacers (always lit / never lit: the constant).
    Empty for a marker or a spacer (its reading is the constant alone)."""
    if partner(s) is None:
        return []
    js = [s]
    for d in range(1, BAND + 1):
        for j in (s - d, s + d):
            if partner(j) is not None and j != partner(s) and partner(j) not in js:
                js.append(j)
    return sorted(js)


class RigModel:
    """Slot s = o[s] + A[s] @ lit (A banded). Starts from the locate picture: each cell's white minus the dark level,
    no bleed."""

    def __init__(self, white, dark0, dark_slots=None):
        w = np.asarray(white, np.float64)
        self.o = np.full(TC_SLOTS, float(dark0)) if dark_slots is None else np.asarray(dark_slots, np.float64).copy()
        for s in SPACERS:
            self.o[s] = w[s]
        self.A = np.zeros((TC_SLOTS, TC_SLOTS))
        for s in range(TC_SLOTS):
            if s not in SPACERS:
                self.A[s, s] = max(w[s] - self.o[s], 1.0)
        self.ref = float(np.mean([self.A[s, s] for s in MARKERS]))

    def mu(self, lit):
        return self.o[None, :] + lit @ self.A.T

    def refit(self, V, lit, gain, off, min_n=40):
        """Least squares per slot from samples (V rows) whose lit pattern is known, each normalised by its fitted gain
        and offset. Returns the number of samples used."""
        n = len(V)
        if n < min_n:
            return 0
        Vn = (np.asarray(V) - off[:, None]) / gain[:, None]
        for s in range(TC_SLOTS):
            js = neighbours(s)
            X = np.concatenate([lit[:, js], np.ones((n, 1))], axis=1)
            coef, *_ = np.linalg.lstsq(X, Vn[:, s], rcond=None)
            self.A[s, :] = 0.0
            self.A[s, js] = coef[:-1]
            self.o[s] = coef[-1]
        return n


def _fit_pairs(v, m0, m1):
    """v (n, S); m0, m1 (n, c, S): least squares v ~ a*m0 + b*m1 + beta per sample and candidate with a, b >= 0
    (b = 0 when m1 is m0). Returns a, b, beta, rss (n, c)."""
    n, c, S = m0.shape
    vv = np.broadcast_to(v[:, None, :], (n, c, S))
    one = np.ones_like(m0)

    def solve(cols):
        X = np.stack(cols, axis=-1)  # n c S k
        G = np.einsum("ncsk,ncsl->nckl", X, X)
        r = np.einsum("ncsk,ncs->nck", X, vv)
        G = G + np.eye(G.shape[-1]) * 1e-9
        p = np.linalg.solve(G, r[..., None])[..., 0]
        res = vv - np.einsum("ncsk,nck->ncs", X, p)
        return p, np.einsum("ncs,ncs->nc", res, res)

    p1, rss1 = solve([m0, one])
    a, b, beta, rss = p1[..., 0], np.zeros((n, c)), p1[..., 1], rss1
    differ = np.abs(m1 - m0).max(axis=-1) > 1e-9
    if differ.any():
        p2, rss2 = solve([m0, m1, one])
        ok2 = differ & (p2[..., 0] >= 0) & (p2[..., 1] >= 0) & (rss2 < rss)
        a = np.where(ok2, p2[..., 0], a)
        b = np.where(ok2, p2[..., 1], b)
        beta = np.where(ok2, p2[..., 2], beta)
        rss = np.where(ok2, rss2, rss)
        # the later frame alone
        p3, rss3 = solve([m1, one])
        ok3 = differ & (rss3 < rss)
        a = np.where(ok3, 0.0, a)
        b = np.where(ok3, p3[..., 0], b)
        beta = np.where(ok3, p3[..., 1], beta)
        rss = np.where(ok3, rss3, rss)
    return a, b, beta, rss


# The acceptance rule: the best candidate must explain the slots well (rms residual under FIT_TOL of a lit cell's
# contrast) and clearly better than every candidate that is not its neighbour (MARGIN); DARK_TOL as decode().
FIT_TOL, MARGIN, DARK_TOL = 0.12, 2.0, 0.3


def model_decode(V, cands, model, fit_tol=FIT_TOL, margin=MARGIN):
    """V (n, 21); cands: per sample a tuple (ids, codes, locate flags) of candidate frames in order (consecutive ids
    are consecutive frames). Returns per sample (status, id, w, gain, offset, lit, e1, e2): e1 the best candidate's
    rms residual and e2 the best non-neighbouring candidate's, both in units of a lit cell's contrast."""
    out = []
    for k, v in enumerate(V):
        fids, codes, locs = cands[k]
        if len(fids) == 0:
            out.append(("unmatched", None, None, None, None, None, None, None))
            continue
        l0 = np.array([slot_lit(int(c), bool(lc)) for c, lc in zip(codes, locs)], np.float64)
        # the next frame of each candidate (consecutive in the log: the next entry; codes: +1)
        nxt_c = np.append(codes[1:], (codes[-1] + 1) % TC_MOD)
        nxt_l = np.append(locs[1:], locs[-1])
        l1 = np.array([slot_lit(int(c), bool(lc)) for c, lc in zip(nxt_c, nxt_l)], np.float64)
        has_next = np.append(np.diff(fids) == 1, False)
        l1 = np.where(has_next[:, None], l1, l0)
        m0, m1 = model.mu(l0), model.mu(l1)
        a, b, beta, rss = (x[0] for x in _fit_pairs(np.asarray(v, np.float64)[None, :], m0[None], m1[None]))
        i = int(np.argmin(rss))
        g = a[i] + b[i]
        if g < DARK_TOL:
            out.append(("dark", None, None, None, None, None, None, None))
            continue
        e1 = math.sqrt(rss[i] / TC_SLOTS) / (g * model.ref)
        far = np.abs(np.arange(len(fids)) - i) >= 2
        e2 = math.sqrt(float(rss[far].min()) / TC_SLOTS) / (g * model.ref) if far.any() else float("inf")
        w = float(b[i] / g)
        if locs[i] or (has_next[i] and w > 0.5 and nxt_l[i]):
            st = "locate"
        elif e1 > fit_tol:
            st = "poor"
        elif e2 < margin * e1:
            st = "ambiguous"
        else:
            st = "ok"
        lit = (1 - w) * l0[i] + w * l1[i]
        out.append((st, int(fids[i]), w if has_next[i] else 0.0, float(g), float(beta[i]), lit, e1, e2))
    return out


def code_candidates(n):
    """No app log: every code is a candidate (the decoder then reads all bits, as decode() does)."""
    fids = np.arange(TC_MOD)
    return [(fids, fids, np.zeros(TC_MOD, np.int64))] * n


def app_candidates(app, t_ns, lo_ms, hi_ms):
    """The frames the app submitted between t - hi_ms and t - lo_ms (their codes and locate flags)."""
    te = app["t_end"]
    out = []
    for t in t_ns:
        a, b = np.searchsorted(te, [t - hi_ms * 1e6, t - lo_ms * 1e6])
        j = np.arange(a, b)
        out.append((j, app["frame"][j] % TC_MOD, app["locate"][j]))
    return out


def model_decode_run(V, model, cands_fn, iters=3):
    """Decode, refit the rig model from the clearest single-frame samples, decode again. The first refit takes the
    samples whose best candidate stands out most (e2 / e1), since the starting model (no bleed) fits none of them
    well on a rig with bleed; later refits take the accepted ones."""
    V = np.asarray(V, np.float64)
    cands = cands_fn()
    res = None
    for it in range(iters + 1):
        res = model_decode(V, cands, model)
        if it == iters:
            break
        single = [k for k, r in enumerate(res) if r[0] in ("ok", "poor", "ambiguous") and (r[2] < 0.1 or r[2] > 0.9)]
        sel = [k for k in single if res[k][0] == "ok"]
        if len(sel) < max(40, len(single) // 4):
            ratio = np.array([res[k][7] / max(res[k][6], 1e-9) for k in single])
            sel = [single[i] for i in np.argsort(-ratio)[:max(len(single) // 4, 1)] if ratio[i] >= 1.5]
        if len(sel) < 40:
            break
        lit = np.array([np.round(res[k][5]) for k in sel])
        gain = np.array([res[k][3] for k in sel])
        off = np.array([res[k][4] for k in sel])
        model.refit(V[sel], lit, gain, off)
    return res


def read_app(path):
    rows = []
    with open(path) as f:
        for line in f:
            if line.startswith("#") or line.startswith("frame"):
                continue
            p = line.strip().split(",")
            if len(p) != 6:
                continue
            rows.append([int(x) for x in p])
    if not rows:
        raise SystemExit("oqvr-lat: no frames in %s" % path)
    a = np.array(rows, dtype=np.int64)
    return {"frame": a[:, 0], "code": a[:, 1], "locate": a[:, 2], "t_wait": a[:, 3], "t_end": a[:, 4],
            "pdt": a[:, 5]}


def match(app, t_ns, k, w):
    """The app frame a sample shows: the latest frame f with f mod 2^bits == k submitted before the sample."""
    fr, te = app["frame"], app["t_end"]
    last = np.searchsorted(te, t_ns, side="right") - 1
    if last < 0:
        return None
    f = int(fr[last]) - ((int(fr[last]) - k) % TC_MOD)
    j = last - (int(fr[last]) - f)
    if j < 0 or int(fr[j]) != f:
        j = int(np.searchsorted(fr, f))
        if j >= len(fr) or int(fr[j]) != f:
            return None
    if app["locate"][j]:
        return None
    t_ref = float(te[j])
    if w and j + 1 < len(te):
        t_ref += w * float(te[j + 1] - te[j])
    return f, t_ref, j


def pct(x, p):
    return float(np.percentile(x, p)) if len(x) else None


def summarise(lat_ms):
    x = np.sort(np.asarray(lat_ms, dtype=np.float64))
    n = len(x)
    if not n:
        return {"n": 0}
    lo = max(int(math.floor(n / 2 - 1.96 * math.sqrt(n) / 2)), 0)
    hi = min(int(math.ceil(n / 2 + 1.96 * math.sqrt(n) / 2)), n - 1)
    sd = float(x.std(ddof=1)) if n > 1 else 0.0
    return {"n": n, "mean": float(x.mean()), "sd": sd, "se_mean": sd / math.sqrt(n), "min": float(x[0]),
            "p5": pct(x, 5), "p10": pct(x, 10), "p50": pct(x, 50), "p90": pct(x, 90), "p95": pct(x, 95),
            "p99": pct(x, 99), "max": float(x[-1]), "p50_ci95": [float(x[lo]), float(x[hi])]}


# ---- the capture chain's slip ------------------------------------------------------------------------------------
# A camera feeding an HDMI capture card runs on its own clock: the card's buffer timestamp is when the card sent a
# frame, and the frame it sent is the newest the camera had finished. The two clocks differ by a few hundred ppm,
# so the delay from the camera's exposure to the card's timestamp walks across one camera frame interval and jumps
# back (a sawtooth of one source period: 20 ms for a 50 Hz HDMI signal). Seen as latency it adds up to a source
# period of spread and, over a run that holds a fraction of a cycle, a bias. The correction puts each sample back on
# the camera's own frame grid: t' = t - ((t - psi) mod P), P = the source frame interval in the PC's clock.
#   'dup': the card runs at or above the source rate and repeats a source frame now and then (the same slot values
#          twice): counting the distinct frames gives each sample's source index m, and t' = psi + m * P with P and
#          psi from the card's timestamps alone (the lower envelope of t - m * P).
#   'fit': the card takes every n-th source frame (no repeats to see): P and psi from the decoded latencies, the
#          values that leave the least spread (median absolute deviation) on a grid of P within +-SLIP_PPM of the
#          nominal source interval. Needs a jump inside the run to place psi; the summary reports how many.
SLIP_PPM = 600


def slip_dup(t_ns, dup, P_nom_ms):
    """Card timestamps t_ns and duplicate flags (True: the same source frame as the previous card frame). Returns
    (slip_ms per frame, P_ms, info) or None when there are fewer than two repeats."""
    t = (np.asarray(t_ns, np.float64) - t_ns[0]) / 1e6
    dup = np.asarray(dup, bool)
    if dup.sum() < 2:
        return None
    # timestamp gaps (frames the card dropped) count as the source frames they span
    dt = np.diff(t)
    step = np.median(dt)
    skipped = np.maximum(np.round(dt / step) - 1, 0)
    adv = np.concatenate([[0], np.where(dup[1:], 0, 1) + skipped * (step / P_nom_ms)])
    m = np.round(np.cumsum(adv))
    P = np.polyfit(m, t, 1)[0]
    for _ in range(3):  # refine on the lower envelope (the frames sent right after the camera finished them)
        r = t - m * P
        lo = r <= np.percentile(r, 5) + 0.25 * P_nom_ms
        if lo.sum() > 3 and np.ptp(m[lo]) > 0:
            P = np.polyfit(m[lo], t[lo], 1)[0]
    r = t - m * P
    psi = np.percentile(r, 0.5)
    slip = r - psi
    bad = int(np.sum((slip < -0.5) | (slip > P + 0.5)))
    return slip, float(P), {"method": "dup", "repeats": int(dup.sum()), "P_ms": float(P),
                            "inconsistent": bad, "wraps": int(dup.sum())}


def slip_fit(t_ns, lag_ms, P_nom_ms, t_all_ns=None, ppm=SLIP_PPM, steps=241, phases=200):
    """P and psi that leave the decoded latencies the least spread. Returns (slip_ms for t_all_ns, P, info)."""
    t0 = t_ns[0] if t_all_ns is None else t_all_ns[0]
    t = (np.asarray(t_ns, np.float64) - t0) / 1e6
    lag = np.asarray(lag_ms, np.float64)
    best = None
    for P in P_nom_ms * (1 + np.linspace(-ppm, ppm, steps) * 1e-6):
        psi = (np.arange(phases) / phases * P)[:, None]
        c = lag[None, :] - np.mod(t[None, :] - psi, P)
        med = np.median(c, axis=1)
        cost = np.mean(np.abs(c - med[:, None]), axis=1)
        i = int(np.argmin(cost))
        if best is None or cost[i] < best[0]:
            best = (float(cost[i]), float(P), float(psi[i, 0]))
    cost, P, psi = best
    ta = t if t_all_ns is None else (np.asarray(t_all_ns, np.float64) - t0) / 1e6
    slip = np.mod(ta - psi, P)
    wraps = int(np.sum(np.abs(np.diff(slip)) > P / 2))
    raw_mad = float(np.mean(np.abs(lag - np.median(lag))))
    return slip, P, {"method": "fit", "P_ms": P, "wraps": wraps, "mad_before_ms": raw_mad, "mad_after_ms": cost}


def card_grid(t_ns):
    """The kernel's buffer timestamps of a camera that sends frames on its own steady clock, as a straight line.
    uvcvideo takes the timestamp while it handles the USB transfer that carries the frame's first packet, so the
    stamps fall on the transfer grid (4 ms steps seen on the capture card: 40.000 ms intervals and one of 36 ms
    every 9 s for a 39.98 ms frame clock): each stamp is late by 0..one step. A line through the lower envelope of
    the stamps against the frame index removes that (the stamps themselves stay as recorded in cam.csv; this is the
    analysis' reading of them). Returns (t_line_ns, info); t_line_ns is None when the stamps are not a steady clock
    (residuals over a quarter frame)."""
    t = np.asarray(t_ns, np.int64)
    n = len(t)
    if n < 10:
        return None, {"applied": False, "why": "too few frames"}
    d = np.diff(t).astype(np.float64)
    T0 = float(np.median(d))
    k = np.concatenate([[0], np.cumsum(np.maximum(np.round(d / T0), 1))])
    x = (t - t[0]).astype(np.float64)
    T, a = np.polyfit(k, x, 1)
    r = x - (a + k * T)
    spread = float(np.percentile(r, 99.5) - np.percentile(r, 0.5))
    info = {"frame_ms": float(T / 1e6), "stamp_spread_ms": spread / 1e6,
            "steps_ms": sorted({round(float(v) / 1e6, 1) for v in d})[:6], "dropped": int(k[-1] - (n - 1))}
    if spread > T0 / 4:
        info.update(applied=False, why="the stamps are not a steady clock")
        return None, info
    lo = float(np.percentile(r, 0.5))
    info["applied"] = True
    return (t[0] + np.round(a + lo + k * T)).astype(np.int64), info


def find_repeats(V, tol=0.05):
    """Consecutive samples with the same slot values (to tol grey levels): the card sent the same source frame twice."""
    V = np.asarray(V, np.float64)
    d = np.abs(np.diff(V, axis=0)).max(axis=1) if len(V) > 1 else np.zeros(0)
    return np.concatenate([[False], d <= tol])


def analyze_samples(app, cam_rows, geom, readout_ms=0.0, exposure_ms=0.0, offset_ms=0.0, decoder="model",
                    window_ms=60.0, slip="auto", source_fps=50.0, dup=None, dejitter=True):
    """cam_rows: (t_ns, seq, [21 slot means]). The time of a sample: the buffer timestamp + the strip's row
    share of the readout - half the exposure + offset (the camera's timestamp convention; constant for one
    camera and placement, so it cancels in a comparison of two headsets with the same rig), minus the capture chain's
    slip when slip is 'auto' / 'dup' / 'fit' (see slip_dup)."""
    corr = (geom["row_frac"] * readout_ms - exposure_ms / 2 + offset_ms) * 1e6
    if decoder == "legacy":
        return _analyze_legacy(app, cam_rows, geom, corr, readout_ms, exposure_ms, offset_ms)
    t_all = np.array([r[0] for r in cam_rows], dtype=np.int64)
    grid_info = {"applied": False}
    if dejitter:
        line, grid_info = card_grid(t_all)
        if line is not None:
            t_all = line
    V = np.array([r[2] for r in cam_rows], dtype=np.float64)
    model = RigModel(geom["white"], geom["dark"], geom.get("dark_slots"))
    tc = t_all + corr
    # Stage 1: a wide window (every frame of the last 1.5 s: the 8 bits are unique over 2.1 s at 120 Hz) for the
    # latency's rough value; stage 2: +-window_ms around it.
    res1 = model_decode_run(V, model, lambda: app_candidates(app, tc, 0.0, 1500.0), iters=2)
    rough = [(tc[k] - app["t_end"][r[1]]) / 1e6 for k, r in enumerate(res1) if r[0] == "ok"]
    centre = float(np.median(rough)) if rough else None
    if centre is not None:
        lo, hi = max(centre - window_ms, 0.0), centre + window_ms
        res = model_decode_run(V, model, lambda: app_candidates(app, tc, lo, hi), iters=2)
    else:
        res = res1
    counts = {"ok": 0, "locate": 0, "dark": 0, "poor": 0, "ambiguous": 0, "unmatched": 0}
    keep, lat_raw, js, ws = [], [], [], []
    for k, r in enumerate(res):
        st, j, w = r[0], r[1], r[2]
        if st == "ok" and app["locate"][j]:
            st = "locate"
        if st != "ok":
            counts[st] += 1
            continue
        t_ref = float(app["t_end"][j])
        if w and j + 1 < len(app["t_end"]):
            t_ref += w * float(app["t_end"][j + 1] - app["t_end"][j])
        counts["ok"] += 1
        keep.append(k)
        js.append(j)
        ws.append(w)
        lat_raw.append((tc[k] - t_ref) / 1e6)
    lat_raw = np.array(lat_raw)
    slip_info, slip_ms = {"method": "off"}, np.zeros(len(t_all))
    P_nom = 1000.0 / source_fps if source_fps else None
    if slip != "off" and P_nom:
        got = None
        if slip in ("auto", "dup"):
            rep = find_repeats(V) if dup is None else np.asarray(dup, bool)
            got = slip_dup(t_all, rep, P_nom)
        if got is None and slip in ("auto", "fit") and len(keep) >= 20:
            got = slip_fit(t_all[keep], lat_raw, P_nom, t_all_ns=t_all)
        if got is not None:
            slip_ms, _P, slip_info = got
    lat = lat_raw - slip_ms[keep] if len(keep) else lat_raw
    t_ok = [float(tc[k] - slip_ms[k] * 1e6) for k in keep]
    pdt_err = [(t_ok[i] - float(app["pdt"][js[i]])) / 1e6 for i in range(len(keep))]
    pdt_off = float(np.median(app["pdt"] - app["t_wait"])) / 1e6
    period = app_period(app["t_end"])
    res_d = {"decoder": "model", "window_ms": [lo, hi] if centre is not None else None,
             "counts": counts, "samples": len(cam_rows), "two_frame_samples": int(sum(1 for w in ws if 0.1 < w < 0.9)),
             "distinct_frames": len(set(js)), "latency_ms": summarise(lat),
             "latency_raw_ms": summarise(lat_raw), "slip": slip_info, "stamps": grid_info,
             "time_correction_ms": corr / 1e6, "readout_ms": readout_ms, "exposure_ms": exposure_ms,
             "offset_ms": offset_ms, "app_frames": int(len(app["frame"])),
             "app_period_ms": period / 1e6 if period else None,
             "phase": phase_bias(t_ok, period),
             "pdt_minus_wait_ms_median": pdt_off,
             "rig_model": {"bleed": bleed_summary(model)}}
    if 0 < pdt_off < 1000:
        res_d["photon_minus_pdt_ms"] = summarise(pdt_err)
    return res_d, list(lat)


def bleed_summary(model):
    """Per bit cell (slots 3..): how strongly it follows its own state (own minus its complement's bleed, grey levels
    per lit cell, in the run's normalisation) and the largest bleed from another neighbouring cell as a share of it.
    A clean reading: own near the locate contrast, bleed near 0."""
    out = {}
    for s in range(3, 3 + 2 * TC_BITS):
        own = float(model.A[s, s])
        nb = max((abs(float(model.A[s, j])) for j in neighbours(s) if j != s), default=0.0)
        out[str(s)] = {"own": round(own, 1), "bleed": round(nb / max(abs(own), 1e-6), 2)}
    return out


def _analyze_legacy(app, cam_rows, geom, corr, readout_ms, exposure_ms, offset_ms):
    """The per-bit threshold decoder (decode()), as in the first version of this tool."""
    counts = {"ok": 0, "dark": 0, "weak": 0, "mixed": 0, "multi": 0, "unmatched": 0}
    lat, mixed_w, pdt_err, frames_seen, t_ok = [], 0, [], set(), []
    for t_ns, _seq, vals in cam_rows:
        st, k, w = decode(vals, geom["white"], geom["dark"])
        if st != "ok":
            counts[st] += 1
            continue
        t = t_ns + corr
        m = match(app, t, k, w)
        if m is None:
            counts["unmatched"] += 1
            continue
        f, t_ref, j = m
        counts["ok"] += 1
        mixed_w += 1 if w else 0
        frames_seen.add(f)
        lat.append((t - t_ref) / 1e6)
        t_ok.append(t)
        pdt_err.append((t - float(app["pdt"][j])) / 1e6)
    pdt_off = float(np.median(app["pdt"] - app["t_wait"])) / 1e6
    period = app_period(app["t_end"])
    res = {"decoder": "legacy", "counts": counts, "samples": len(cam_rows), "two_frame_samples": mixed_w,
           "distinct_frames": len(frames_seen), "latency_ms": summarise(lat),
           "time_correction_ms": corr / 1e6, "readout_ms": readout_ms, "exposure_ms": exposure_ms,
           "offset_ms": offset_ms, "app_frames": int(len(app["frame"])),
           "app_period_ms": period / 1e6 if period else None,
           "phase": phase_bias(t_ok, period),
           "pdt_minus_wait_ms_median": pdt_off}
    # predictedDisplayTime is comparable only when the runtime's XrTime is CLOCK_MONOTONIC (then pdt - wait is a
    # few frames); the photon - pdt numbers are reported only then.
    if 0 < pdt_off < 1000:
        res["photon_minus_pdt_ms"] = summarise(pdt_err)
    return res, lat


def app_period(t_end):
    """The app's frame period (the server paces it at the headset's refresh), precise over the whole log: every gap
    counted in whole periods of the median gap, the total time divided by the total count."""
    if len(t_end) < 3:
        return 0.0
    d = np.diff(np.asarray(t_end, dtype=np.float64))
    p0 = float(np.median(d))
    if p0 <= 0:
        return 0.0
    n = np.round(d / p0)
    keep = n >= 1
    return float(d[keep].sum() / n[keep].sum())


def phase_bias(t_ns, period_ns, grid=200):
    """The camera samples the panel's flashes: with the exposure equal to one panel period every sample holds one
    flash at an unknown place in its window, and the estimate (the window's centre) is off by that place. Uniformly
    spread sample phases average this out; a camera rate locked to the panel (30 fps at 120 Hz) does not. Returns the
    worst-case mean error over the unknown flash phase for the phases the samples actually had (exact for an
    exposure of one period; the app's period stands for the panel's)."""
    if len(t_ns) < 2 or not period_ns:
        return {"bound_ms": None}
    t = np.asarray(t_ns, dtype=np.float64)
    th = np.mod(t - t[0], period_ns) / period_ns
    res = abs(np.mean(np.exp(2j * np.pi * th)))
    worst = 0.0
    for phi in np.arange(grid) / grid:
        e = np.mod(phi - th + 0.5, 1.0) - 0.5
        worst = max(worst, abs(float(e.mean())))
    hist = np.bincount(np.minimum((th * 10).astype(int), 9), minlength=10)
    return {"bound_ms": worst * period_ns / 1e6, "resultant": float(res), "bins10": [int(x) for x in hist]}


def fmt_summary(res):
    s = res["latency_ms"]
    c = res["counts"]
    lines = ["oqvr-lat: samples %d (%s decoder): %s; two-frame samples %d" %
             (res["samples"], res.get("decoder", "?"), ", ".join("%s %d" % kv for kv in c.items()),
              res["two_frame_samples"])]
    st = res.get("stamps", {})
    if st.get("frame_ms"):
        lines.append("oqvr-lat: camera stamps: frame %.4f ms, steps %s ms, spread %.2f ms, %s" %
                     (st["frame_ms"], st.get("steps_ms"), st.get("stamp_spread_ms", 0),
                      "read as a straight line" if st.get("applied") else "used as they are"))
    sl = res.get("slip", {})
    if sl.get("method") not in (None, "off"):
        lines.append("oqvr-lat: capture chain slip (%s): source frame %.4f ms, %d jumps in the run%s" %
                     (sl["method"], sl["P_ms"], sl.get("wraps", 0),
                      ", spread %.2f -> %.2f ms" % (sl["mad_before_ms"], sl["mad_after_ms"])
                      if "mad_before_ms" in sl else ""))
        r = res.get("latency_raw_ms", {})
        if r.get("n"):
            lines.append("oqvr-lat: before the slip correction: p50 %.2f ms mean %.2f sd %.2f" % (r["p50"], r["mean"],
                                                                                              r["sd"]))
    if s["n"]:
        lines.append("oqvr-lat: latency (submit -> photon) n=%d p50 %.2f ms (95%% %.2f..%.2f) mean %.2f +- %.2f sd %.2f "
                     "p10 %.2f p90 %.2f p99 %.2f min %.2f max %.2f" %
                     (s["n"], s["p50"], s["p50_ci95"][0], s["p50_ci95"][1], s["mean"], 1.96 * s["se_mean"],
                      s["sd"], s["p10"], s["p90"], s["p99"], s["min"], s["max"]))
    if "photon_minus_pdt_ms" in res and res["photon_minus_pdt_ms"]["n"]:
        p = res["photon_minus_pdt_ms"]
        lines.append("oqvr-lat: photon - predictedDisplayTime p50 %.2f ms p10 %.2f p90 %.2f" % (p["p50"], p["p10"],
                                                                                              p["p90"]))
    ph = res.get("phase", {})
    if ph.get("bound_ms") is not None:
        lines.append("oqvr-lat: camera/panel phase: worst-case bias +-%.2f ms (resultant %.2f; 0 = spread, 1 = locked)%s" %
                     (ph["bound_ms"], ph["resultant"],
                      "  WARNING: the camera rate is locked to the panel: use 25 fps" if ph["bound_ms"] > 1.5 else ""))
    lines.append("oqvr-lat: time correction %+.2f ms (readout %.2f, exposure %.2f, offset %.2f); app period %.3f ms" %
                 (res["time_correction_ms"], res["readout_ms"], res["exposure_ms"], res["offset_ms"],
                  res["app_period_ms"] or 0))
    return "\n".join(lines)


def compare(ra, rb):
    a, b = ra["latency_ms"], rb["latency_ms"]
    d50 = b["p50"] - a["p50"]
    ha = (a["p50_ci95"][1] - a["p50_ci95"][0]) / 2
    hb = (b["p50_ci95"][1] - b["p50_ci95"][0]) / 2
    dm = b["mean"] - a["mean"]
    se = math.sqrt(a["se_mean"] ** 2 + b["se_mean"] ** 2)
    return {"p50_diff_ms": d50, "p50_diff_halfwidth_ms": math.sqrt(ha * ha + hb * hb), "mean_diff_ms": dm,
            "mean_diff_ci95_ms": [dm - 1.96 * se, dm + 1.96 * se],
            "correction_diff_ms": rb["time_correction_ms"] - ra["time_correction_ms"]}


# Student t quantiles (two-sided 95 %) for small numbers of runs
_T95 = {1: 12.71, 2: 4.30, 3: 3.18, 4: 2.78, 5: 2.57, 6: 2.45, 7: 2.36, 8: 2.31, 9: 2.26, 10: 2.23}


def compare_sets(ra_list, rb_list):
    """B - A over several runs a side, the run as the unit: every connection paces the app at its own phase to
    the headset's display (predictedDisplayTime - wait differs from run to run by a few ms), so the spread
    between runs, not the samples within one, sets the uncertainty. Welch's t interval on the per-run means."""
    def side(rs, key):
        return np.array([r[key]["mean"] for r in rs if key in r and r[key].get("n")], dtype=np.float64)
    out = {}
    for key in ("latency_ms", "photon_minus_pdt_ms"):
        a, b = side(ra_list, key), side(rb_list, key)
        if len(a) == 0 or len(b) == 0:
            continue
        d = float(b.mean() - a.mean())
        va = a.var(ddof=1) / len(a) if len(a) > 1 else float("nan")
        vb = b.var(ddof=1) / len(b) if len(b) > 1 else float("nan")
        se = math.sqrt(va + vb) if len(a) > 1 and len(b) > 1 else float("nan")
        if se == se and se > 0:
            dof = (va + vb) ** 2 / ((va ** 2 / (len(a) - 1) if va else 0) + (vb ** 2 / (len(b) - 1) if vb else 0)
                                    or 1e-12)
            t = _T95.get(max(1, min(int(dof), 10)), 1.96 if dof > 10 else 12.71)
            ci = [d - t * se, d + t * se]
        else:
            ci = None
        out[key] = {"diff_ms": d, "ci95_ms": ci, "a_runs": [float(x) for x in a], "b_runs": [float(x) for x in b]}
    pa = [r["pdt_minus_wait_ms_median"] for r in ra_list]
    pb = [r["pdt_minus_wait_ms_median"] for r in rb_list]
    out["pdt_minus_wait_diff_ms"] = float(np.mean(pb) - np.mean(pa))
    return out


# ---- V4L2 (ctypes; capture only, the one control read is the exposure) ------------------------------------------
def _ioc(d, nr, size):
    return (d << 30) | (size << 16) | (ord("V") << 8) | nr


class v4l2_capability(ctypes.Structure):
    _fields_ = [("driver", ctypes.c_char * 16), ("card", ctypes.c_char * 32), ("bus_info", ctypes.c_char * 32),
                ("version", ctypes.c_uint32), ("capabilities", ctypes.c_uint32), ("device_caps", ctypes.c_uint32),
                ("reserved", ctypes.c_uint32 * 3)]


class v4l2_pix_format(ctypes.Structure):
    _fields_ = [(n, ctypes.c_uint32) for n in ("width", "height", "pixelformat", "field", "bytesperline",
                                               "sizeimage", "colorspace", "priv", "flags", "ycbcr_enc",
                                               "quantization", "xfer_func")]


class _fmt_union(ctypes.Union):
    _fields_ = [("pix", v4l2_pix_format), ("raw", ctypes.c_uint64 * 25)]


class v4l2_format(ctypes.Structure):
    _fields_ = [("type", ctypes.c_uint32), ("fmt", _fmt_union)]


class v4l2_requestbuffers(ctypes.Structure):
    _fields_ = [("count", ctypes.c_uint32), ("type", ctypes.c_uint32), ("memory", ctypes.c_uint32),
                ("capabilities", ctypes.c_uint32), ("flags", ctypes.c_uint8), ("reserved", ctypes.c_uint8 * 3)]


class timeval(ctypes.Structure):
    _fields_ = [("tv_sec", ctypes.c_long), ("tv_usec", ctypes.c_long)]


class v4l2_timecode(ctypes.Structure):
    _fields_ = [("type", ctypes.c_uint32), ("flags", ctypes.c_uint32), ("frames", ctypes.c_uint8),
                ("seconds", ctypes.c_uint8), ("minutes", ctypes.c_uint8), ("hours", ctypes.c_uint8),
                ("userbits", ctypes.c_uint8 * 4)]


class _m_union(ctypes.Union):
    _fields_ = [("offset", ctypes.c_uint32), ("userptr", ctypes.c_ulong), ("planes", ctypes.c_void_p),
                ("fd", ctypes.c_int32)]


class v4l2_buffer(ctypes.Structure):
    _fields_ = [("index", ctypes.c_uint32), ("type", ctypes.c_uint32), ("bytesused", ctypes.c_uint32),
                ("flags", ctypes.c_uint32), ("field", ctypes.c_uint32), ("timestamp", timeval),
                ("timecode", v4l2_timecode), ("sequence", ctypes.c_uint32), ("memory", ctypes.c_uint32),
                ("m", _m_union), ("length", ctypes.c_uint32), ("reserved2", ctypes.c_uint32),
                ("request_fd", ctypes.c_int32)]


class v4l2_fract(ctypes.Structure):
    _fields_ = [("numerator", ctypes.c_uint32), ("denominator", ctypes.c_uint32)]


class v4l2_captureparm(ctypes.Structure):
    _fields_ = [("capability", ctypes.c_uint32), ("capturemode", ctypes.c_uint32), ("timeperframe", v4l2_fract),
                ("extendedmode", ctypes.c_uint32), ("readbuffers", ctypes.c_uint32), ("reserved", ctypes.c_uint32 * 4)]


class _parm_union(ctypes.Union):
    _fields_ = [("capture", v4l2_captureparm), ("raw", ctypes.c_uint8 * 200)]


class v4l2_streamparm(ctypes.Structure):
    _fields_ = [("type", ctypes.c_uint32), ("parm", _parm_union)]


class v4l2_control(ctypes.Structure):
    _fields_ = [("id", ctypes.c_uint32), ("value", ctypes.c_int32)]


VIDIOC_QUERYCAP = _ioc(2, 0, ctypes.sizeof(v4l2_capability))
VIDIOC_G_FMT = _ioc(3, 4, ctypes.sizeof(v4l2_format))
VIDIOC_S_FMT = _ioc(3, 5, ctypes.sizeof(v4l2_format))
VIDIOC_REQBUFS = _ioc(3, 8, ctypes.sizeof(v4l2_requestbuffers))
VIDIOC_QUERYBUF = _ioc(3, 9, ctypes.sizeof(v4l2_buffer))
VIDIOC_QBUF = _ioc(3, 15, ctypes.sizeof(v4l2_buffer))
VIDIOC_DQBUF = _ioc(3, 17, ctypes.sizeof(v4l2_buffer))
VIDIOC_STREAMON = _ioc(1, 18, ctypes.sizeof(ctypes.c_int))
VIDIOC_STREAMOFF = _ioc(1, 19, ctypes.sizeof(ctypes.c_int))
VIDIOC_G_PARM = _ioc(3, 21, ctypes.sizeof(v4l2_streamparm))
VIDIOC_S_PARM = _ioc(3, 22, ctypes.sizeof(v4l2_streamparm))
VIDIOC_G_CTRL = _ioc(3, 27, ctypes.sizeof(v4l2_control))
BUF_TYPE_CAPTURE, MEMORY_MMAP = 1, 1
CID_EXPOSURE_AUTO, CID_EXPOSURE_ABSOLUTE = 0x009A0901, 0x009A0902
TS_MASK, TS_MONOTONIC = 0xE000, 0x2000
CAP_VIDEO_CAPTURE, CAP_STREAMING = 0x1, 0x04000000


def fourcc(s):
    return ord(s[0]) | ord(s[1]) << 8 | ord(s[2]) << 16 | ord(s[3]) << 24


DEVICE_RE = re.compile(r"^/dev/video[0-9]+$")


TS_SRC_MASK, TS_SRC_SOE = 0x70000, 0x10000


def buffer_time(b):
    """The kernel's timestamp of a dequeued buffer (ns) and its clock and source flags: the one time source of every
    capture format (YUYV, GREY and MJPEG frames all come through VIDIOC_DQBUF the same way)."""
    t_ns = b.timestamp.tv_sec * 1000000000 + b.timestamp.tv_usec * 1000
    mono = (b.flags & TS_MASK) == TS_MONOTONIC
    src = "start of exposure" if (b.flags & TS_SRC_MASK) == TS_SRC_SOE else "end of frame"
    return t_ns, mono, src


_DHT = None


def _std_dht():
    """The JPEG standard Huffman tables (ITU T.81 annex K) as DHT segments: UVC MJPEG frames often leave them out.
    Taken from a tiny JPEG that Pillow encodes in memory with its default (standard) tables."""
    global _DHT
    if _DHT is None:
        import io
        from PIL import Image
        bio = io.BytesIO()
        Image.new("L", (8, 8)).convert("RGB").save(bio, "JPEG", quality=75, optimize=False)
        d = bio.getvalue()
        segs, i = [], 2
        while i < len(d) - 4 and d[i] == 0xFF and d[i + 1] != 0xDA:
            ln = (d[i + 2] << 8) | d[i + 3]
            if d[i + 1] == 0xC4:
                segs.append(d[i:i + 2 + ln])
            i += 2 + ln
        _DHT = b"".join(segs)
    return _DHT


def mjpeg_luma(data):
    """The luma plane of one MJPEG frame, decoded in memory (Pillow); nothing is written anywhere."""
    import io
    from PIL import Image
    data = bytes(data)
    sos = data.find(b"\xff\xda")
    if sos > 0 and data.find(b"\xff\xc4", 0, sos) < 0:
        data = data[:2] + _std_dht() + data[2:]
    im = Image.open(io.BytesIO(data))
    im.draft("L", im.size)
    if im.mode != "L":
        im = im.convert("L")
    a = np.asarray(im, dtype=np.float32)
    im.close()
    return a


FORMATS = ("YUYV", "MJPG", "GREY")


class Webcam:
    """A V4L2 capture device, memory-mapped buffers; frames come out as 8-bit luma arrays (copies are not kept).
    Formats: YUYV and GREY (uncompressed) and MJPG (decoded in memory). The time of every frame is the kernel's
    buffer timestamp (buffer_time), whatever the format. `repeat` tells whether the last frame's bytes were the
    same as the one before (the card sent the same picture twice)."""

    def __init__(self, path, size=None, fps=None, nbuf=4, fmt="YUYV"):
        if not DEVICE_RE.match(path):
            raise SystemExit("oqvr-lat: --device must be /dev/videoN (got %s)" % path)
        if fmt not in FORMATS:
            raise SystemExit("oqvr-lat: --format must be one of %s" % ", ".join(FORMATS))
        self.fd = os.open(path, os.O_RDWR | os.O_NONBLOCK)
        cap = v4l2_capability()
        fcntl.ioctl(self.fd, VIDIOC_QUERYCAP, cap)
        caps = cap.device_caps or cap.capabilities
        if not (caps & CAP_VIDEO_CAPTURE and caps & CAP_STREAMING):
            raise SystemExit("oqvr-lat: %s is not a streaming capture device" % path)
        self.card = cap.card.decode(errors="replace")
        f = v4l2_format(type=BUF_TYPE_CAPTURE)
        fcntl.ioctl(self.fd, VIDIOC_G_FMT, f)
        if size:
            f.fmt.pix.width, f.fmt.pix.height = size
        f.fmt.pix.pixelformat = fourcc(fmt)
        f.fmt.pix.field = 1  # V4L2_FIELD_NONE
        fcntl.ioctl(self.fd, VIDIOC_S_FMT, f)
        pf = f.fmt.pix.pixelformat
        if pf != fourcc(fmt):
            raise SystemExit("oqvr-lat: %s offers no %s at this size" % (path, fmt))
        self.fmt = fmt
        self.w, self.h, self.bpl = f.fmt.pix.width, f.fmt.pix.height, f.fmt.pix.bytesperline
        if size and (self.w, self.h) != tuple(size):
            raise SystemExit("oqvr-lat: %s gave %dx%d for %dx%d" % (path, self.w, self.h, size[0], size[1]))
        if fps:
            sp = v4l2_streamparm(type=BUF_TYPE_CAPTURE)
            sp.parm.capture.timeperframe.numerator = 1
            sp.parm.capture.timeperframe.denominator = int(fps)
            fcntl.ioctl(self.fd, VIDIOC_S_PARM, sp)
        sp = v4l2_streamparm(type=BUF_TYPE_CAPTURE)
        fcntl.ioctl(self.fd, VIDIOC_G_PARM, sp)
        tpf = sp.parm.capture.timeperframe
        self.fps = tpf.denominator / tpf.numerator if tpf.numerator else None
        self.exposure_auto = self._ctrl(CID_EXPOSURE_AUTO)
        self.exposure_100us = self._ctrl(CID_EXPOSURE_ABSOLUTE)
        rb = v4l2_requestbuffers(count=nbuf, type=BUF_TYPE_CAPTURE, memory=MEMORY_MMAP)
        fcntl.ioctl(self.fd, VIDIOC_REQBUFS, rb)
        self.maps = []
        for i in range(rb.count):
            b = v4l2_buffer(index=i, type=BUF_TYPE_CAPTURE, memory=MEMORY_MMAP)
            fcntl.ioctl(self.fd, VIDIOC_QUERYBUF, b)
            self.maps.append(mmap.mmap(self.fd, b.length, mmap.MAP_SHARED, mmap.PROT_READ, offset=b.m.offset))
            fcntl.ioctl(self.fd, VIDIOC_QBUF, b)
        fcntl.ioctl(self.fd, VIDIOC_STREAMON, ctypes.c_int(BUF_TYPE_CAPTURE))
        self.ts_monotonic = None
        self.ts_source = None
        self.repeat = False
        self._last = None

    def _ctrl(self, cid):
        c = v4l2_control(id=cid)
        try:
            fcntl.ioctl(self.fd, VIDIOC_G_CTRL, c)
            return int(c.value)
        except OSError:
            return None

    def frame(self, timeout=2.0):
        """(t_ns, sequence, luma array) of the next frame; the array is a fresh copy, dropped by the caller."""
        r, _, _ = select.select([self.fd], [], [], timeout)
        if not r:
            raise SystemExit("oqvr-lat: no frame from the camera in %.1f s" % timeout)
        b = v4l2_buffer(type=BUF_TYPE_CAPTURE, memory=MEMORY_MMAP)
        fcntl.ioctl(self.fd, VIDIOC_DQBUF, b)
        try:
            t_ns, self.ts_monotonic, self.ts_source = buffer_time(b)
            buf = self.maps[b.index]
            if self.fmt == "MJPG":
                data = bytes(buf[:b.bytesused])
                try:
                    img = mjpeg_luma(data)
                    if img.shape != (self.h, self.w):
                        img = None
                except Exception:           # a short, broken or empty frame
                    img = None
                if img is None:
                    self.bad = getattr(self, "bad", 0) + 1
                    if self.bad > 200:
                        raise SystemExit("oqvr-lat: the camera sends only broken MJPEG frames")
            else:
                data = bytes(buf[:self.bpl * self.h])
                raw = np.frombuffer(data, dtype=np.uint8).reshape(self.h, self.bpl)
                y = raw[:, 0:2 * self.w:2] if self.fmt == "YUYV" else raw[:, :self.w]
                img = y.astype(np.float32)
            dig = hashlib.blake2b(data, digest_size=8).digest()
            self.repeat = dig == self._last
            self._last = dig
            del data
        finally:
            fcntl.ioctl(self.fd, VIDIOC_QBUF, b)
        if img is None:                     # some cards pad a slower source with empty 4-byte frames
            return self.frame(timeout)
        self.bad = 0
        return t_ns, int(b.sequence), img

    def close(self):
        try:
            fcntl.ioctl(self.fd, VIDIOC_STREAMOFF, ctypes.c_int(BUF_TYPE_CAPTURE))
        finally:
            for m in self.maps:
                m.close()
            os.close(self.fd)


# ---- capture -----------------------------------------------------------------------------------------------------
class RunningMax:
    """The pixel-wise maximum and mean of the frames of the last `seconds`, kept per short block (memory: a few
    pictures, never the frames themselves)."""

    def __init__(self, seconds, block_s=0.25):
        self.n = max(int(math.ceil(seconds / block_s)), 1)
        self.block_ns = int(block_s * 1e9)
        self.blocks = []  # [start_ns, max image, sum image, count]

    def add(self, t_ns, img):
        if self.blocks and t_ns - self.blocks[-1][0] < self.block_ns:
            np.maximum(self.blocks[-1][1], img, out=self.blocks[-1][1])
            self.blocks[-1][2] += img
            self.blocks[-1][3] += 1
        else:
            self.blocks.append([t_ns, np.array(img, dtype=np.float32, copy=True),
                                np.array(img, dtype=np.float32, copy=True), 1])
            if len(self.blocks) > self.n:
                self.blocks.pop(0)

    def full(self):
        return len(self.blocks) >= self.n

    def image(self, seconds=None):
        bl = self.blocks if seconds is None else self.blocks[-max(int(round(seconds * 1e9 / self.block_ns)), 1):]
        return np.maximum.reduce([b[1] for b in bl])

    def toggle(self):
        """Maximum minus mean: high where the picture changes (the bit cells: lit about half the time), low on a
        still scene and on the always-lit markers (the strobe's dark band, which darkens everything now and then,
        moves the mean only a little)."""
        return self.image() - sum(b[2] for b in self.blocks) / sum(b[3] for b in self.blocks)

    def clear(self):
        self.blocks = []


def locate_window(rm, refine=True, **kw):
    """The strip in a running maximum: as a locate picture first (the locate phase: the eye black, every cell lit),
    else by the cells that changed (the normal phase, any still scene around the strip). Returns (geometry, the
    maximum picture)."""
    errs = []
    for sec in (0.5, None):  # the locate phase: a short maximum is enough and stays inside the phase
        pic = rm.image(sec)
        try:
            return locate(pic, refine=refine, **kw), pic
        except LocateError as e:
            errs.append(str(e))
    try:
        return locate(pic, refine=refine, toggle=rm.toggle(), **kw), pic
    except LocateError as e:
        raise LocateError("%s; by the changing cells: %s" % (errs[-1], e))


# The normal phase lights every cell within 256 frames (2.1 s at 120 Hz, 2.8 s at 90 Hz): a running maximum over
# LOCATE_S seconds is a locate picture, so neither capture nor align needs the app's locate phase.
LOCATE_S = 3.0


def locate_stream(frames, seconds=LOCATE_S, every_s=0.5, refine=True):
    """Feed frames (t_ns, seq, img) until the strip is found in the running maximum of the last `seconds` (tried
    every every_s). Returns (geometry, number of frames used)."""
    rm, last_err, last_try = RunningMax(seconds), None, None
    for i, (t_ns, seq, img) in enumerate(frames):
        rm.add(t_ns, img)
        if len(rm.blocks) >= 2 and (last_try is None or t_ns - last_try >= every_s * 1e9):
            last_try = t_ns
            try:
                g, _pic = locate_window(rm, refine=refine)
                rm.clear()
                return g, i
            except LocateError as e:
                last_err = str(e)
    raise LocateError(last_err or "no frames")


def geom_public(g):
    return {k: v for k, v in g.items() if k != "idx"}


def write_cam(out, meta, rows, repeats=None):
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, "cam.json"), "w") as f:
        json.dump(meta, f, indent=1)
    with open(os.path.join(out, "cam.csv"), "w", newline="") as f:
        wr = csv.writer(f)
        wr.writerow(["t_ns", "seq"] + ["s%d" % i for i in range(TC_SLOTS)] +
                    (["repeat"] if repeats is not None else []))
        for i, (t, s, v) in enumerate(rows):
            wr.writerow([t, s] + ["%.2f" % x for x in v] + ([int(repeats[i])] if repeats is not None else []))


def read_cam(out, with_repeats=False):
    with open(os.path.join(out, "cam.json")) as f:
        meta = json.load(f)
    rows, reps = [], []
    with open(os.path.join(out, "cam.csv")) as f:
        rd = csv.reader(f)
        head = next(rd)
        has_rep = head[-1] == "repeat"
        for r in rd:
            rows.append((int(r[0]), int(r[1]), [float(x) for x in r[2:2 + TC_SLOTS]]))
            reps.append(bool(int(r[-1])) if has_rep else False)
    if with_repeats:
        return meta, rows, (reps if has_rep else None)
    return meta, rows


def open_camera(args):
    size = tuple(int(x) for x in args.size.split("x")) if args.size else None
    return Webcam(args.device, size, args.fps, fmt=args.format)


def cam_meta(args, cam):
    return {"device": args.device, "card": cam.card, "width": cam.w, "height": cam.h, "fps": cam.fps,
            "format": cam.fmt, "exposure_auto": cam.exposure_auto, "exposure_100us": cam.exposure_100us,
            "source_fps": args.source_fps}


def cmd_capture(args):
    cam = open_camera(args)
    meta = cam_meta(args, cam)
    print("oqvr-lat: %s %dx%d %s fps %s, exposure_auto %s, exposure %s x 100 us" %
          (cam.card, cam.w, cam.h, cam.fmt, cam.fps, cam.exposure_auto, cam.exposure_100us), flush=True)
    rows, reps = [], []
    try:
        t0 = time.monotonic()

        def live():
            while True:
                if time.monotonic() - t0 > args.locate_timeout:
                    raise LocateError("no strip within %d s" % args.locate_timeout)
                yield cam.frame()
        try:
            geom, _ = locate_stream(live())
        except LocateError as e:
            raise SystemExit("oqvr-lat: locate failed: %s (is the strip in view? `oqvr_lat.py align` helps)" % e)
        print("oqvr-lat: strip found: slot %.1f px, height %.1f px, angle %.1f deg, row %.2f of the height, "
              "contrast %.0f over dark %.0f, spacing uneven by %.2f slot (registered: %s)" %
              (geom["slot_px"], 2 * geom["half_height_px"], geom["angle_deg"], geom["row_frac"],
               min(np.delete(geom["white"], SPACERS)) - geom["dark"], geom["dark"], geom["uneven_slots"],
               geom["registration"]["method"]), flush=True)
        t1 = time.monotonic()
        while time.monotonic() - t1 < args.seconds:
            t_ns, seq, img = cam.frame()
            rows.append((t_ns, seq, extract(geom, img)))
            reps.append(cam.repeat)
            del img
    finally:
        cam.close()
    meta["timestamps"] = "monotonic" if cam.ts_monotonic else "not monotonic (cannot be compared with the app log)"
    meta["timestamp_source"] = "kernel buffer timestamp (VIDIOC_DQBUF), %s" % cam.ts_source
    meta["geometry"] = geom_public(geom)
    write_cam(args.out, meta, rows, reps)
    print("oqvr-lat: %d samples in %s/cam.csv (%d repeated frames)" % (len(rows), args.out, sum(reps)))
    return 0


def geom_from_meta(meta):
    g = dict(meta["geometry"])
    return g


def cmd_analyze(args):
    meta, rows, reps = read_cam(args.cam, with_repeats=True)
    app = read_app(args.app)
    exp = args.exposure_ms
    if exp is None:
        exp = meta["exposure_100us"] / 10.0 if meta.get("exposure_auto") == 1 and meta.get("exposure_100us") else 0.0
    src = args.source_fps if args.source_fps is not None else meta.get("source_fps", 50.0)
    res, _ = analyze_samples(app, rows, geom_from_meta(meta), args.readout_ms, exp, args.offset_ms,
                             decoder=args.decoder, window_ms=args.window_ms, slip=args.slip,
                             source_fps=src if src else None, dup=reps, dejitter=not args.raw_stamps)
    res["camera"] = {k: meta[k] for k in meta if k != "geometry"}
    res["geometry"] = meta["geometry"]
    warn = []
    if meta.get("timestamps") != "monotonic":
        warn.append("the camera's timestamps are not CLOCK_MONOTONIC: the latencies are meaningless")
    tilt = abs(((meta["geometry"]["angle_deg"] + 90) % 180) - 90)
    if tilt > 10:
        warn.append("the strip is %.0f deg off level: its cells are read by different sensor rows" % tilt)
    if not src and not args.exposure_ms and not (meta.get("exposure_auto") == 1 and meta.get("exposure_100us")):
        warn.append("the exposure is not manual: set it to one panel period (v4l2-ctl) for a known window")
    sl = res.get("slip", {})
    if sl.get("method") == "fit" and sl.get("wraps", 0) < 1:
        warn.append("the capture chain's slip did not wrap inside this run: its correction is not anchored (run "
                    "longer, or capture at a rate at or above the camera's HDMI rate)")
    res["warnings"] = warn
    with open(os.path.join(args.cam, "result.json"), "w") as f:
        json.dump(res, f, indent=1)
    print(fmt_summary(res))
    for w in warn:
        print("oqvr-lat: WARNING: " + w)
    return 0 if res["latency_ms"]["n"] else 3


def cmd_compare(args):
    if args.a_runs or args.b_runs:
        if not (args.a_runs and args.b_runs):
            raise SystemExit("oqvr-lat: --a and --b both take one or more result.json")
        ra_l, rb_l = [], []
        for lst, names in ((ra_l, args.a_runs), (rb_l, args.b_runs)):
            for n in names:
                with open(n) as f:
                    lst.append(json.load(f))
        d = compare_sets(ra_l, rb_l)
        for key, label in (("latency_ms", "submit -> photon"),
                           ("photon_minus_pdt_ms", "photon - predictedDisplayTime")):
            if key in d:
                x = d[key]
                print("oqvr-lat: B - A %s: %+.2f ms%s; runs A %s, B %s" %
                      (label, x["diff_ms"], " (95%% %.2f..%.2f)" % tuple(x["ci95_ms"]) if x["ci95_ms"] else "",
                       " ".join("%.2f" % v for v in x["a_runs"]), " ".join("%.2f" % v for v in x["b_runs"])))
        print("oqvr-lat: B - A predictedDisplayTime - wait (the runtime's pacing): %+.2f ms" % d["pdt_minus_wait_diff_ms"])
        return 0
    if not (args.a and args.b):
        raise SystemExit("oqvr-lat: compare A.json B.json, or --a A1.json ... --b B1.json ...")
    with open(args.a) as f:
        ra = json.load(f)
    with open(args.b) as f:
        rb = json.load(f)
    d = compare(ra, rb)
    print("oqvr-lat: B - A: p50 %+.2f ms (+-%.2f), mean %+.2f ms (95%% %.2f..%.2f); time corrections differ by %.2f ms" %
          (d["p50_diff_ms"], d["p50_diff_halfwidth_ms"], d["mean_diff_ms"], d["mean_diff_ci95_ms"][0],
           d["mean_diff_ci95_ms"][1], d["correction_diff_ms"]))
    if "photon_minus_pdt_ms" in ra and "photon_minus_pdt_ms" in rb:
        pa, pb = ra["photon_minus_pdt_ms"], rb["photon_minus_pdt_ms"]
        print("oqvr-lat: B - A: photon - predictedDisplayTime mean %+.2f ms; predictedDisplayTime - wait %+.2f ms" %
              (pb["mean"] - pa["mean"], rb["pdt_minus_wait_ms_median"] - ra["pdt_minus_wait_ms_median"]))
    return 0


# ---- align: a live readout for placing and focusing the camera ---------------------------------------------------
def cell_separation(geom, img):
    """How well the cells stand apart in a locate picture (focus): per bit cell, (cell - gap) / (cell - dark) on
    the profile along the axis, the gap being the darkest point halfway to the next cell. 1 = sharp, 0 = merged.
    Returns (median, first quarter of the strip, last quarter)."""
    img = np.asarray(img, np.float32)
    hgt, wid = img.shape
    c, u = np.array(geom["centre"]), np.array(geom["axis"])
    n = np.array([-u[1], u[0]])
    yy, xx = np.mgrid[0:hgt, 0:wid]
    pa = (xx - c[0]) * u[0] + (yy - c[1]) * u[1]
    pb = (xx - c[0]) * n[0] + (yy - c[1]) * n[1]
    pos = np.array(geom["slot_axis_px"])
    slot = geom["slot_px"]
    lo, hi = float(pos.min() - 2 * slot), float(pos.max() + 2 * slot)
    bc = geom["band_px"]
    prof = profile(img, pa, pb, bc, geom["half_height_px"], lo, hi, 0.5)
    if prof is None:
        return None, None, None
    at = lambda x: np.interp((x - lo) / 0.5, np.arange(len(prof)), prof)  # noqa: E731
    sep = []
    for s in range(3, 2 + 2 * TC_BITS):
        a, b = pos[s], pos[s + 1]
        g = min(at(np.linspace(a, b, 9)[2:7]))
        cell = 0.5 * (at(a) + at(b))
        sep.append((cell - g) / max(cell - geom["dark"], 1e-6))
    sep = np.clip(np.array(sep), 0, 1)
    q = max(len(sep) // 4, 1)
    return float(np.median(sep)), float(sep[:q].mean()), float(sep[-q:].mean())


def advice(st):
    """Words for the readout from the numbers of one second."""
    out = []
    if not st.get("found"):
        return ["strip not found: %s" % st.get("why", "?")]
    W, H = st["width"], st["height"]
    dx, dy = st["centre"][0] - W / 2, st["centre"][1] - H / 2
    if abs(dx) > 0.08 * W:
        out.append("strip %d px %s of centre: pan the camera %s" % (abs(dx), "right" if dx > 0 else "left",
                                                                  "right" if dx > 0 else "left"))
    if abs(dy) > 0.08 * H:
        out.append("strip %d px %s of centre: tilt the camera %s" % (abs(dy), "below" if dy > 0 else "above",
                                                                   "down" if dy > 0 else "up"))
    tilt = ((st["angle_deg"] + 90) % 180) - 90
    if abs(tilt) > 1.5:
        out.append("level it: roll the camera %.1f deg %s (seen from behind)" %
                   (abs(tilt), "clockwise" if tilt > 0 else "counter-clockwise"))
    if st["slot_px"] < 20:
        out.append("zoom in (slot %.0f px, 20+ reads well)" % st["slot_px"])
    if st["contrast"] < 60:
        out.append("too dark: open the aperture or raise ISO (contrast %.0f)" % st["contrast"])
    if st["white_max"] >= 250:
        out.append("too bright: cells clip at 255")
    if st["dark"] > 40:
        out.append("glare: dark level %.0f (shade the lens, clean it, aim through its middle)" % st["dark"])
    sep = st.get("sharp")
    if sep is not None and sep < 0.35:
        out.append("focus (cells %.0f %% apart)" % (100 * sep))
    if sep is not None and st.get("sharp_ends") and abs(st["sharp_ends"][0] - st["sharp_ends"][1]) > 0.2:
        out.append("one end is blurred (%.0f %% / %.0f %%): centre the strip in the lens" %
                   tuple(100 * x for x in st["sharp_ends"]))
    if st.get("decode") is not None and st["decode"] < 0.8 and not out:
        out.append("few samples decode: check the strobe band (exposure one panel period) and the focus")
    return out or ["good"]


def align_status(geom, frames_vals, locate_img):
    """The numbers for one readout: geometry, contrast, focus and the share of the recent samples that decode
    (without the app's log: every code is a candidate)."""
    white = np.delete(np.array(geom["white"]), SPACERS)
    st = {"found": True, "width": geom["width"], "height": geom["height"], "centre": geom["centre"],
          "angle_deg": geom["angle_deg"], "slot_px": geom["slot_px"], "dark": geom["dark"],
          "contrast": float(white.min() - geom["dark"]), "white_max": float(white.max()),
          "uneven": geom["uneven_slots"]}
    st["sharp"], a, b = cell_separation(geom, locate_img)
    st["sharp_ends"] = (a, b) if a is not None else None
    st["phase"] = None
    if len(frames_vals) >= 10:
        V = np.array(frames_vals)
        bits = V[:, 3:3 + 2 * TC_BITS]
        half = geom["dark"] + 0.5 * (np.array(geom["white"])[3:3 + 2 * TC_BITS] - geom["dark"])
        if np.mean(np.all(bits > half, axis=1)) > 0.8:
            st["phase"] = "locate"
    if len(frames_vals) >= 10 and st["phase"] is None:
        model = RigModel(geom["white"], geom["dark"], geom.get("dark_slots"))
        res = model_decode_run(np.array(frames_vals), model, lambda: code_candidates(len(frames_vals)), iters=1)
        st["decode"] = sum(1 for r in res if r[0] == "ok") / len(res)
    else:
        st["decode"] = None
    return st


def fmt_align(st, fps, repeats):
    if not st.get("found"):
        return "align: %s | %.1f fps, %d repeats/s" % ("; ".join(advice(st)), fps, repeats)
    return ("align: slot %.1f px, centre (%+.0f, %+.0f) px, tilt %+.1f deg, contrast %.0f, dark %.0f, cells apart "
            "%s, spacing uneven %.2f slot, decode %s | %.1f fps, %d repeats/s | %s" %
            (st["slot_px"], st["centre"][0] - st["width"] / 2, st["centre"][1] - st["height"] / 2,
             ((st["angle_deg"] + 90) % 180) - 90, st["contrast"], st["dark"],
             "%.0f %%" % (100 * st["sharp"]) if st["sharp"] is not None else "-", st["uneven"],
             "%.0f %%" % (100 * st["decode"]) if st["decode"] is not None else
             ("- (locate phase)" if st.get("phase") == "locate" else "-"), fps, repeats,
             "; ".join(advice(st))))


def run_align(frames, seconds=None, emit=print, window_s=LOCATE_S):
    """The align loop over frames (t_ns, seq, img, repeat): every second one line. Pictures stay in memory only (a
    running maximum of the last window_s and the current frame)."""
    rm = RunningMax(window_s)
    vals, t_start, t_line, n_sec, rep_sec, geom, lines = [], None, None, 0, 0, None, []
    for t_ns, _seq, img, rep in frames:
        t_start = t_ns if t_start is None else t_start
        t_line = t_ns if t_line is None else t_line
        rm.add(t_ns, img)
        n_sec += 1
        rep_sec += int(bool(rep))
        if geom is not None:
            vals.append(extract(geom, img))
            vals = vals[-200:]
        del img
        if t_ns - t_line >= 1e9:
            fps = n_sec * 1e9 / (t_ns - t_line)
            st = {"found": False, "why": "no frames"}
            if len(rm.blocks) >= 2:
                pic = None
                try:
                    g, pic = locate_window(rm)
                    if geom is None or abs(g["centre"][0] - geom["centre"][0]) > 2 or \
                            abs(g["centre"][1] - geom["centre"][1]) > 2 or abs(g["slot_px"] - geom["slot_px"]) > 0.5:
                        vals = []
                    geom = g
                    st = align_status(geom, vals, pic)
                except LocateError as e:
                    geom, vals = None, []
                    st = {"found": False, "why": str(e)}
                del pic
            line = fmt_align(st, fps, int(round(rep_sec * 1e9 / (t_ns - t_line))))
            emit(line)
            lines.append(st)
            t_line, n_sec, rep_sec = t_ns, 0, 0
        if seconds is not None and t_ns - t_start >= seconds * 1e9:
            break
    return lines


def cmd_align(args):
    cam = open_camera(args)
    print("oqvr-lat: align: %s %dx%d %s fps %s; numbers only, nothing is saved; Ctrl-C to stop" %
          (cam.card, cam.w, cam.h, cam.fmt, cam.fps), flush=True)

    def live():
        while True:
            t_ns, seq, img = cam.frame()
            yield t_ns, seq, img, cam.repeat
    try:
        run_align(live(), seconds=args.seconds, emit=lambda s: print(s, flush=True))
    except KeyboardInterrupt:
        pass
    finally:
        cam.close()
    return 0


# ---- the synthetic rig (selftest) --------------------------------------------------------------------------------
class Sim:
    """A strobed panel showing the stream, seen through the headset's lens by a rolling-shutter camera, directly (a
    webcam: source_fps None) or through an HDMI capture card (source_fps: the camera's own frame clock).

    App: frames submitted every `period` (jitter), a slot skipped now and then. Stream: frame f is ready on the
    headset at t_end(f) + lat_f (base + gamma jitter). Panel: every vsync shows the newest ready frame; the camera's
    eye flashes for `strobe_ms` at vsync + strobe_off. Camera: source frame m starts its readout at s_m; row r is
    exposed over [s_m + r/H*readout - E, s_m + r/H*readout]. Webcam: the buffer timestamp is s_m. Capture card:
    card frame k leaves at c_k (its own clock, card_fps * (1 + card_ppm)) with the newest source frame finished
    (s_m + readout + chain_ms <= c_k); its timestamp is c_k rounded up to the USB transfer grid (stamp_step_ms).
    The rig's optics: blur (sigma px, growing to blur_end at the far end), a gain falling to vignette_end at the far
    end, glare added everywhere (the dark level), and cells spaced unevenly (distort: the middle's shift in slots,
    distort_s: an S-shaped part)."""

    def __init__(self, seed=1, base_ms=35.0, jitter_ms=2.0, period_ms=1000 / 120, cam_fps=25.0, exposure_ms=None,
                 readout_ms=20.0, strobe_ms=0.67, strobe_off_ms=6.2, size=(640, 480), angle_deg=3.0, flip=False,
                 px_per_tan=457.0, centre=(330.0, 250.0), blur=1.2, noise=2.0, locate_s=3.0, seconds=25.0,
                 skip_rate=0.01, cam_start_s=-1.0, clutter=True, blur_end=None, vignette_end=1.0, glare=0.0,
                 distort=0.0, distort_s=0.0, source_fps=None, source_ppm=0.0, card_ppm=0.0, chain_ms=0.0,
                 stamp_step_ms=0.0, white=200.0):
        self.r = np.random.default_rng(seed)
        self.__dict__.update(dict(base_ms=base_ms, jitter_ms=jitter_ms, period_ms=period_ms, cam_fps=cam_fps,
                                  exposure_ms=exposure_ms if exposure_ms is not None else period_ms,
                                  readout_ms=readout_ms, strobe_ms=strobe_ms, strobe_off_ms=strobe_off_ms,
                                  size=size, angle=math.radians(angle_deg + (180 if flip else 0)),
                                  k=px_per_tan, centre=centre, blur=blur, noise=noise, locate_s=locate_s,
                                  seconds=seconds, skip_rate=skip_rate, cam_start_s=cam_start_s, clutter=clutter,
                                  blur_end=blur_end, vignette_end=vignette_end, glare=glare, distort=distort,
                                  distort_s=distort_s, source_fps=source_fps, source_ppm=source_ppm,
                                  card_ppm=card_ppm, chain_ms=chain_ms, stamp_step_ms=stamp_step_ms, white=white))
        self.t0 = 5_000_000_000  # ns
        self._app()
        self._panel()
        self._masks()

    def _app(self):
        p = self.period_ms * 1e6
        n = int((self.seconds + self.locate_s) * 1000 / self.period_ms)
        slots = np.arange(n) + np.cumsum(self.r.random(n) < self.skip_rate)
        t_end = self.t0 + slots * p + self.r.normal(0, 0.3e6, n)
        t_end = np.maximum.accumulate(t_end).astype(np.int64)
        lat = self.base_ms + self.r.gamma(2.0, self.jitter_ms / 2.0, n)
        self.app = {"frame": np.arange(n, dtype=np.int64), "code": np.array([gray(i) for i in range(n)]),
                    "locate": ((t_end - t_end[0]) < self.locate_s * 1e9).astype(np.int64),
                    "t_wait": t_end - int(2e6), "t_end": t_end, "pdt": t_end + int(30e6)}
        self.ready = t_end + (lat * 1e6).astype(np.int64)

    def _panel(self):
        p = self.period_ms * 1e6
        t_last = self.app["t_end"][-1] + 200e6
        vs = self.t0 + 1.37e6 + np.arange(int((t_last - self.t0) / p)) * p
        order = np.maximum.accumulate(self.ready)
        shown = np.searchsorted(order, vs, side="right") - 1  # newest ready frame (frames only move forward)
        self.flash = vs + self.strobe_off_ms * 1e6
        self.shown = shown

    def _masks(self):
        w, h = self.size
        S, H = float(TC_SLOT_TAN), float(TC_HALF_H_TAN)
        x0, m = -0.5 * TC_SLOTS * S, 0.5 * (1 - float(TC_FILL)) * S
        # the region of interest: the backing plus the blur's reach
        half = math.hypot((TC_SLOTS / 2 + 1.5) * S, H + S) * self.k
        reach = 3 * max(self.blur or 0, self.blur_end or 0) + 4
        cx, cy = self.centre
        self.r0, self.r1 = max(int(cy - half - reach), 0), min(int(cy + half + reach) + 1, h)
        self.c0, self.c1 = max(int(cx - half - reach), 0), min(int(cx + half + reach) + 1, w)
        yy, xx = np.mgrid[self.r0:self.r1, self.c0:self.c1].astype(np.float64)
        ca, sa = math.cos(self.angle), math.sin(self.angle)
        dx, dy = xx - cx, yy - cy
        xt = (dx * ca + dy * sa) / self.k
        yt = (-dx * sa + dy * ca) / self.k
        u = np.clip((xt - x0) / (TC_SLOTS * S), 0, 1)
        b2, b3 = 4 * u * (1 - u), 10.4 * u * (1 - u) * (u - 0.5)
        xt = xt - S * (self.distort * b2 + self.distort_s * b3)  # the cells' own coordinate at this pixel
        self.u = u.astype(np.float32)
        inband = np.abs(yt) <= H
        self.backing = (xt >= x0 - S) & (xt <= x0 + (TC_SLOTS + 1) * S) & (np.abs(yt) <= H + S)
        cells = []
        for s in range(TC_SLOTS):
            if s == 0:  # the left marker: one block two slots wide (slot 1 is part of it)
                cm = inband & (xt >= x0 + m) & (xt <= x0 + 2 * S - m)
            elif s == 1:
                cm = np.zeros_like(inband)
            else:
                cm = inband & (xt >= x0 + s * S + m) & (xt <= x0 + (s + 1) * S - m)
            cells.append(cm.astype(np.float32))
        self.cells = np.stack(cells)
        self.gain = (1.0 - (1.0 - self.vignette_end) * self.u).astype(np.float32)
        Y, X = np.mgrid[0:h, 0:w].astype(np.float32)
        scene = (0.5 + 0.5 * np.sin(X / 23.0) * np.cos(Y / 17.0)).astype(np.float32)
        vign = (1.0 - 0.25 * (((X - cx) / w) ** 2 + ((Y - cy) / h) ** 2) * 4).astype(np.float32)
        back = np.ones((h, w), bool)
        back[self.r0:self.r1, self.c0:self.c1] = ~self.backing
        self.clutter_full = (120 * scene * back * vign).astype(np.float32)
        self.vign_roi = vign[self.r0:self.r1, self.c0:self.c1]
        bg_noise = self.r.normal(0, self.noise, (h, w)).astype(np.float32)
        self.bg = {}
        for loc in (True, False):
            img = np.zeros((h, w), np.float32) if loc or not self.clutter else self.clutter_full.copy()
            if self.blur:
                img = gblur(img, self.blur)
            self.bg[loc] = np.clip(np.round(img + 6 + self.glare + bg_noise), 0, 255).astype(np.float32)

    def _blur_roi(self, roi):
        if not self.blur:
            return roi
        a = gblur(roi, self.blur)
        if self.blur_end and self.blur_end != self.blur:
            b = gblur(roi, self.blur_end)
            return (1 - self.u) * a + self.u * b
        return a

    def _render(self, s_ns):
        """The picture of the source frame whose readout starts at s_ns, and the truth (or None)."""
        E, R = self.exposure_ms * 1e6, self.readout_ms * 1e6
        h = self.size[1]
        rows = np.arange(self.r0, self.r1)
        row_t = rows / h * R
        lo, hi = np.searchsorted(self.flash, [s_ns - E, s_ns + R])
        roi = np.zeros((self.r1 - self.r0, self.c1 - self.c0), np.float32)
        truth, any_loc = [], None
        cr = int(round(self.centre[1]))
        clutter_roi = self.clutter_full[self.r0:self.r1, self.c0:self.c1]
        for fi in range(lo, hi):
            f = int(self.shown[fi])
            if f < 0:
                continue
            tf = self.flash[fi]
            seen = (s_ns + row_t > tf) & (s_ns + row_t - E <= tf)
            if not seen.any():
                continue
            loc = bool(self.app["locate"][f])
            any_loc = loc if any_loc is None else (any_loc and loc)
            lit = np.array(slot_lit(f, loc), np.float32)
            pat = self.white * self.gain * np.tensordot(lit, self.cells, axes=1) * self.vign_roi
            if self.clutter and not loc:
                pat = pat + clutter_roi
            roi[seen] += pat[seen]
            if self.r0 <= cr < self.r1 and seen[cr - self.r0] and not loc:
                truth.append((tf + self.strobe_ms * 0.5e6 - self.app["t_end"][f]) / 1e6)
        roi = self._blur_roi(roi)
        roi += 6 + self.glare + self.r.normal(0, self.noise, roi.shape).astype(np.float32)
        img = self.bg[bool(any_loc) if any_loc is not None else False].copy()
        img[self.r0:self.r1, self.c0:self.c1] = np.clip(np.round(roi), 0, 255)
        return img, (float(np.mean(truth)) if truth else None)

    def frames(self):
        """Yields (t_ns, seq, img, truth_ms or None, repeat): truth = the mean simulated latency of the flashes the
        strip's centre row saw (the quantity the reader estimates); repeat: the card sent the same source frame as
        before."""
        end = self.app["t_end"][-1]
        if not self.source_fps:
            cam_p = 1e9 / self.cam_fps
            ts, seq = self.t0 + self.cam_start_s * 1e9, 0
            while ts < end:
                img, tr = self._render(ts)
                yield int(ts), seq, img, tr, False
                seq += 1
                ts += cam_p
            return
        P = 1e9 / self.source_fps * (1 + self.source_ppm * 1e-6)
        T = 1e9 / self.cam_fps * (1 + self.card_ppm * 1e-6)
        R, D = self.readout_ms * 1e6, self.chain_ms * 1e6
        s0 = self.t0 + self.cam_start_s * 1e9 + self.r.random() * P
        c = s0 + R + D + self.r.random() * T
        step = self.stamp_step_ms * 1e6
        st_off = self.r.random() * step if step else 0.0
        last_m, cache, seq = None, None, 0
        while c < end + R + D:
            m = int(math.floor((c - R - D - s0) / P))
            rep = m == last_m
            if not rep:
                cache = self._render(s0 + m * P)
                last_m = m
            stamp = c if not step else math.ceil((c - st_off) / step) * step + st_off
            yield int(stamp), seq, cache[0], cache[1], rep
            seq += 1
            c += T


def gblur(img, sigma):
    rad = int(3 * sigma + 0.5)
    x = np.arange(-rad, rad + 1)
    k = np.exp(-0.5 * (x / sigma) ** 2)
    k /= k.sum()
    pad = np.pad(img, rad, mode="edge")
    tmp = sum(k[i] * pad[i:i + img.shape[0], :] for i in range(len(k)))
    return sum(k[i] * tmp[:, i:i + img.shape[1]] for i in range(len(k)))


def run_sim(sim, old=False, both=False, **akw):
    """The sim through the same locate / extract / analyze path as a capture. Returns (result, truths, geometry);
    old: the first version's reading (linear slot spacing, wide masks, per-bit decoder, no stamp or slip
    correction); both: (new, old) from the same frames."""
    gen = sim.frames()

    def stream():
        for t, s, img, tr, rep in gen:
            yield t, s, img

    it = stream()
    rm = RunningMax(LOCATE_S)
    geom = geom_old = None
    for t, s, img in it:
        rm.add(t, img)
        if rm.full():
            try:
                geom, pic = locate_window(rm)
                tog = None if geom.get("found_by") != "toggle" else rm.toggle()
                geom_old = locate(pic, refine=False, core=0.22, core_h=0.45, toggle=tog)
                break
            except LocateError:
                continue
    if geom is None:
        raise LocateError("the sim's strip was not found")
    rows, rows_old, reps, truths = [], [], [], []
    for t, s, img, tr, rep in gen:
        rows.append((t, s, extract(geom, img)))
        rows_old.append((t, s, extract(geom_old, img)))
        reps.append(rep)
        if tr is not None:
            truths.append(tr)
    akw.setdefault("readout_ms", sim.readout_ms)
    akw.setdefault("exposure_ms", sim.exposure_ms)
    if sim.source_fps:
        # the card's sample times are the end of the source frame's readout plus the chain: put them back on the
        # exposure (what --offset-ms would do; it cancels in a comparison anyway)
        akw.setdefault("offset_ms", -(sim.readout_ms + sim.chain_ms))
    out = []
    for which in ((True, False) if both else (old,)):
        if which:
            g = geom_public(geom_old)
            r, _ = analyze_samples(sim.app, rows_old, g, decoder="legacy", slip="off", dejitter=False, **akw)
        else:
            g = geom_public(geom)
            r, _ = analyze_samples(sim.app, rows, g, dup=reps, source_fps=sim.source_fps or None, **akw)
        out.append((r, truths, g))
    return (out[1], out[0]) if both else out[0]


def _check(res, truths, name, tol_extra=0.5, min_yield=0.8):
    s = res["latency_ms"]
    tp50, tmean = float(np.median(truths)), float(np.mean(truths))
    bound = res["phase"]["bound_ms"] or 0.0
    n_after = len(truths)
    if not s["n"]:
        return False, "decoded 0 of %d" % res["samples"], None
    err50, errm = s["p50"] - tp50, s["mean"] - tmean
    good = s["n"] >= min_yield * n_after and abs(err50) <= bound + tol_extra and abs(errm) <= bound + tol_extra
    msg = ("decoded %d (%d after locate) of %d (%.0f %%), p50 %.2f vs simulated %.2f (%+.2f), mean %.2f vs %.2f "
           "(%+.2f), sd %.2f, phase bound +-%.2f; %s" %
           (s["n"], n_after, res["samples"], 100.0 * s["n"] / max(n_after, 1), s["p50"], tp50, err50, s["mean"],
            tmean, errm, s["sd"], bound, ", ".join("%s %d" % kv for kv in res["counts"].items() if kv[1])))
    return good, msg, tmean


# A measured rig: a camera through an HDMI capture card at 720x576 (12 px a slot), the strip 7 deg
# off level on an upside-down headset, blur growing toward one end that is also dimmer, glare, cells unevenly
# spaced, a 50 Hz HDMI source read by a 25 fps card whose clock runs 450 ppm fast, 4 ms USB stamp steps.
RIG576 = dict(size=(720, 576), px_per_tan=12.0 / 0.0262, centre=(377.0, 282.0), angle_deg=-7.4, flip=True,
              blur=1.8, blur_end=3.0, vignette_end=0.55, glare=37.0, distort=0.5, distort_s=0.6, noise=2.0,
              exposure_ms=8.0, readout_ms=15.0, cam_fps=25.0, source_fps=50.0, source_ppm=30.0, card_ppm=-450.0,
              chain_ms=60.0, stamp_step_ms=4.0, white=170.0, seconds=60.0)
# The recommended mode: 1920x1080 MJPEG (32 px a slot) at 60 fps from the same 50 Hz source: the card repeats one
# frame in six, which places every sample on the camera's own clock.
RIG1080 = dict(RIG576, size=(1920, 1080), px_per_tan=32.0 / 0.0262, centre=(960.0, 540.0), blur=3.0,
               blur_end=5.0, glare=69.0, cam_fps=60.0, card_ppm=-450.0, seconds=16.0)


def selftest(out=None, quick=False):
    """Synthetic runs through the whole reader. Pass: the median and mean within the phase bound + 0.5 ms of the
    simulated values, at least 80 % of the samples after the locate phase decoded, a comparison that recovers the
    simulated difference, and the phase warning on a camera locked to the panel. The rig cases also run the first
    version's reading on the same frames (before / after)."""
    ok = True
    report = []
    cases = [
        ("base-120", dict(seed=1, base_ms=35.0)),
        ("plus1f-120", dict(seed=2, base_ms=35.0 + 1000 / 120)),
        ("flip-90", dict(seed=3, base_ms=30.0, period_ms=1000 / 90, flip=True, angle_deg=-4.0)),
        ("locked-30fps", dict(seed=4, base_ms=35.0, cam_fps=30.0, seconds=15.0)),
        ("rig576", dict(RIG576, seed=5, base_ms=35.0)),
        ("rig576-plus1f", dict(RIG576, seed=6, base_ms=35.0 + 1000 / 120)),
        ("rig1080-60", dict(RIG1080, seed=7, base_ms=35.0)),
    ]
    if quick:
        cases = [c for c in cases if c[0] in ("base-120", "rig576")]
    results, truth_mean = {}, {}
    for name, kw in cases:
        sim = Sim(**kw)
        rig = name.startswith("rig")
        if rig:
            (res, truths, gp), (res0, truths0, gp0) = run_sim(sim, both=True)
        else:
            res, truths, gp = run_sim(sim)
        if name.startswith("locked"):
            s = res["latency_ms"]
            tmean = float(np.mean(truths))
            bound = res["phase"]["bound_ms"]
            good = bound > 1.5 and abs(s["mean"] - tmean) <= bound + 0.5
            msg = "mean %.2f vs %.2f, phase bound +-%.2f (the warning)" % (s["mean"], tmean, bound)
        else:
            good, msg, tmean = _check(res, truths, name)
        ok &= good
        results[name], truth_mean[name] = res, tmean
        extra = "slot %.1f px, angle %.1f deg" % (gp["slot_px"], gp["angle_deg"])
        if rig:
            extra += ", spacing uneven %.2f slot, slip %s (%s wraps)" % (gp["uneven_slots"], res["slip"].get("method"),
                                                                       res["slip"].get("wraps"))
        report.append("selftest %-13s %s: %s; %s" % (name, "PASS" if good else "FAIL", msg, extra))
        if rig:
            _g0, msg0, _ = _check(res0, truths0, name)
            report.append("selftest %-13s before (first version on the same frames): %s" % (name, msg0))
    pairs = [] if quick else [("base-120", "plus1f-120"), ("rig576", "rig576-plus1f")]
    for a, b in pairs:
        d = compare(results[a], results[b])
        want = truth_mean[b] - truth_mean[a]
        tol = results[a]["phase"]["bound_ms"] + results[b]["phase"]["bound_ms"] + 0.5
        good = abs(d["mean_diff_ms"] - want) <= tol
        ok &= good
        report.append("selftest compare %-13s %s: mean diff %+.2f ms (95%% %.2f..%.2f), simulated %+.2f, p50 diff "
                      "%+.2f" % (a.split("-")[0], "PASS" if good else "FAIL", d["mean_diff_ms"],
                                 d["mean_diff_ci95_ms"][0], d["mean_diff_ci95_ms"][1], want, d["p50_diff_ms"]))
    print("\n".join(report))
    print("selftest: %s" % ("PASS" if ok else "FAIL"))
    if out:
        os.makedirs(out, exist_ok=True)
        with open(os.path.join(out, "selftest.json"), "w") as f:
            json.dump({"pass": bool(ok), "report": report, "results": results}, f, indent=1)
    return 0 if ok else 1


def main(argv=None):
    ap = argparse.ArgumentParser(prog="oqvr_lat.py", description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)

    def cam_args(c):
        c.add_argument("--device", required=True)
        c.add_argument("--size")
        c.add_argument("--fps", type=float)
        c.add_argument("--format", default="YUYV", choices=FORMATS)
        c.add_argument("--source-fps", type=float, default=50.0,
                       help="the camera's own frame rate behind a capture card (its HDMI signal); 0 for a webcam")

    c = sub.add_parser("capture")
    cam_args(c)
    c.add_argument("--seconds", type=float, required=True)
    c.add_argument("--out", required=True)
    c.add_argument("--locate-timeout", type=float, default=60.0)
    al = sub.add_parser("align")
    cam_args(al)
    al.add_argument("--seconds", type=float)
    a = sub.add_parser("analyze")
    a.add_argument("--cam", required=True)
    a.add_argument("--app", required=True)
    a.add_argument("--readout-ms", type=float, default=0.0)
    a.add_argument("--exposure-ms", type=float)
    a.add_argument("--offset-ms", type=float, default=0.0)
    a.add_argument("--decoder", default="model", choices=("model", "legacy"))
    a.add_argument("--window-ms", type=float, default=60.0)
    a.add_argument("--slip", default="auto", choices=("auto", "dup", "fit", "off"))
    a.add_argument("--source-fps", type=float, help="default: as recorded in cam.json, else 50; 0 = no chain")
    a.add_argument("--raw-stamps", action="store_true", help="use the buffer timestamps as they are")
    p = sub.add_parser("compare")
    p.add_argument("a", nargs="?")
    p.add_argument("b", nargs="?")
    p.add_argument("--a", dest="a_runs", nargs="+", help="several runs of system A (result.json each)")
    p.add_argument("--b", dest="b_runs", nargs="+", help="several runs of system B")
    s = sub.add_parser("selftest")
    s.add_argument("--out")
    s.add_argument("--quick", action="store_true")
    args = ap.parse_args(argv)
    if args.cmd == "capture":
        return cmd_capture(args)
    if args.cmd == "align":
        return cmd_align(args)
    if args.cmd == "analyze":
        return cmd_analyze(args)
    if args.cmd == "compare":
        return cmd_compare(args)
    return selftest(args.out, args.quick)


if __name__ == "__main__":
    sys.exit(main())
