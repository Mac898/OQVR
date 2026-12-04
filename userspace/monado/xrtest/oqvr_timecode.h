// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The latency timecode strip drawn by oqvr-xrtest --timecode and read back through the lens by a camera
 * (tools/latency/oqvr_lat.py, which carries the same layout).
 *
 * One horizontal strip of TC_SLOTS slots, centred on the eye's optical axis (tangent 0, 0) and laid out in tangent
 * space, so it has the same angular size on every runtime and a pinhole camera at the eye sees the slots evenly
 * spaced. Slots, left to right:
 *   0-1   the left marker, always white (one block two slots wide: tells left from right)
 *   2     a spacer, always black (the dark reference)
 *   3..   per bit i (least significant first) slot 3+2i = bit i of the Gray code of the frame counter, slot 4+2i =
 *         its complement (exactly one of the two is white: a picture that mixes two frames shows as a bit whose
 *         two cells are both partly lit)
 *   19    a spacer, always black
 *   20    the right marker, always white
 * Each cell fills the middle TC_FILL of its slot (dark gaps between cells); a black backing one slot wider on
 * every side isolates the strip from the scene behind it. In the locate phase every cell is white and the whole
 * eye is black, so the reader finds the strip by brightness alone.
 *
 * Only the layout lives here (no Vulkan): q2tc_rects gives the rectangles in eye-buffer pixels.
 */
#ifndef OQVR_TIMECODE_H
#define OQVR_TIMECODE_H

#include <stdint.h>

#define TC_BITS 8
#define TC_SLOTS (5 + 2 * TC_BITS) /* 21 */
#define TC_SLOT_TAN 0.0262f        /* one slot: tan(1.5 deg) */
#define TC_FILL 0.7f               /* the lit part of a slot */
#define TC_HALF_H_TAN 0.0437f      /* half the strip's height: tan(2.5 deg) */
#define TC_RECTS_MAX (3 + 2 * TC_BITS)

struct q2tc_rect {
	int32_t x, y;
	uint32_t w, h;
	int white; /* 0: black, 1: white */
};

static inline uint32_t q2tc_gray(uint32_t frame)
{
	uint32_t c = frame & ((1u << TC_BITS) - 1);

	return c ^ (c >> 1);
}

/* One rectangle from tangent bounds (x right, y up) to pixels (x right, y down), clipped to the image; 0 if
 * nothing is left of it. */
static inline int q2tc_rect_px(uint32_t w, uint32_t h, float tl, float tr, float tu, float td, float x0, float x1,
			       float y0, float y1, int white, struct q2tc_rect *o)
{
	float fx0 = (float)w * (x0 - tl) / (tr - tl), fx1 = (float)w * (x1 - tl) / (tr - tl);
	float fy0 = (float)h * (tu - y1) / (tu - td), fy1 = (float)h * (tu - y0) / (tu - td);
	long ix0 = (long)(fx0 + 0.5f), ix1 = (long)(fx1 + 0.5f), iy0 = (long)(fy0 + 0.5f), iy1 = (long)(fy1 + 0.5f);

	if (ix0 < 0)
		ix0 = 0;
	if (iy0 < 0)
		iy0 = 0;
	if (ix1 > (long)w)
		ix1 = (long)w;
	if (iy1 > (long)h)
		iy1 = (long)h;
	if (ix1 <= ix0 || iy1 <= iy0)
		return 0;
	o->x = (int32_t)ix0;
	o->y = (int32_t)iy0;
	o->w = (uint32_t)(ix1 - ix0);
	o->h = (uint32_t)(iy1 - iy0);
	o->white = white;
	return 1;
}

/* The strip for one eye: w x h pixels, the view's field of view as tangents (tl < 0 < tr, td < 0 < tu); frame =
 * the frame counter (its low TC_BITS bits are shown); locate = every cell white. The backing first, then the white
 * cells. Returns the number of rectangles (at most TC_RECTS_MAX). */
static inline int q2tc_rects(uint32_t w, uint32_t h, float tl, float tr, float tu, float td, uint32_t frame,
			     int locate, struct q2tc_rect *out)
{
	const float x0 = -0.5f * TC_SLOTS * TC_SLOT_TAN, m = 0.5f * (1.0f - TC_FILL) * TC_SLOT_TAN;
	uint32_t g = q2tc_gray(frame);
	int n = 0;

	if (!(tr > tl) || !(tu > td) || !w || !h)
		return 0;
	n += q2tc_rect_px(w, h, tl, tr, tu, td, x0 - TC_SLOT_TAN, x0 + (TC_SLOTS + 1) * TC_SLOT_TAN,
			  -TC_HALF_H_TAN - TC_SLOT_TAN, TC_HALF_H_TAN + TC_SLOT_TAN, 0, &out[n]);
	n += q2tc_rect_px(w, h, tl, tr, tu, td, x0 + m, x0 + 2 * TC_SLOT_TAN - m, -TC_HALF_H_TAN, TC_HALF_H_TAN, 1,
			  &out[n]);
	for (int i = 0; i < TC_BITS; i++) {
		int bit = (int)((g >> i) & 1u);

		for (int k = 0; k < 2; k++) {
			int s = 3 + 2 * i + k;

			if (!locate && (k ? bit : !bit))
				continue;
			n += q2tc_rect_px(w, h, tl, tr, tu, td, x0 + s * TC_SLOT_TAN + m, x0 + (s + 1) * TC_SLOT_TAN - m,
					  -TC_HALF_H_TAN, TC_HALF_H_TAN, 1, &out[n]);
		}
	}
	n += q2tc_rect_px(w, h, tl, tr, tu, td, x0 + (TC_SLOTS - 1) * TC_SLOT_TAN + m, x0 + TC_SLOTS * TC_SLOT_TAN - m,
			  -TC_HALF_H_TAN, TC_HALF_H_TAN, 1, &out[n]);
	return n;
}

#endif
