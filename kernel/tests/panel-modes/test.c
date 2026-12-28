// SPDX-License-Identifier: GPL-2.0
/* The panel driver's modes and strobe lines against the vendor kernel's formulas; see run.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define DRM_MODE_TYPE_PREFERRED (1 << 3)
#define DRM_MODE_TYPE_DRIVER (1 << 6)

struct drm_display_mode {
	int clock, hdisplay, hsync_start, hsync_end, htotal;
	int vdisplay, vsync_start, vsync_end, vtotal, type;
	int flags, hskew, vscan;
};

static void put_unaligned_be16(u16 v, u8 *p)
{
	p[0] = v >> 8;
	p[1] = v;
}

static u32 be16(const u8 *p)
{
	return p[0] << 8 | p[1];
}

#include "driver.h"

static int checks, fails;

#define EQ(a, b) do {								\
	long long x = (a), y = (b);						\
	checks++;								\
	if (x != y) {								\
		fails++;							\
		printf("FAIL line %d: %s = %lld, not %lld\n", __LINE__, #a, x, y); \
	}									\
} while (0)
#define OK(c) EQ(!!(c), 1)

/* dsi_display_dfps_calc_front_porch() */
static int vendor_vfp(int hz)
{
	int vtotal = 3664 + 14 + 1 + 7, diff = 120 - hz;

	return 14 + vtotal / hz * diff + vtotal % hz * diff / hz;
}

/* dsi_panel_jdi_update_backlight(), maximum offset 1200 */
static void vendor_strobe(int vfp, u32 duty, u32 level, u32 *right, u32 *left, u32 *lit)
{
	u32 vtotal = 3664 + vfp + 1 + 7, target = vtotal - vfp + 1200;

	*lit = level * vtotal * duty / 1000000;
	*right = vtotal + 1 + 7 - *lit;
	*left = *right + 3664 / 2;
	*right = min(target, *right);
	if (*right > vtotal)
		*right -= vtotal;
	*left = min(target, *left);
	if (*left > vtotal)
		*left -= vtotal;
}

/* Whether any of @n lines from @start (wrapping) is in [a, b) */
static int lit_in(u32 start, u32 n, u32 vtotal, u32 a, u32 b)
{
	for (u32 i = 0; i < n; i++) {
		u32 l = (start + i) % vtotal;

		if (l >= a && l < b)
			return 1;
	}
	return 0;
}

/* A change with the panel on: every pair of the rates, and nothing else */
static void porch_changes(void)
{
	int n = ARRAY_SIZE(hollywood_modes);

	for (int i = 0; i < n; i++) {
		for (int j = 0; j < n; j++)
			EQ(dpu_crtc_only_porch_differs(&hollywood_modes[i], &hollywood_modes[j]), i != j);
	}
#define OTHER(field, by) do {							\
	struct drm_display_mode m = hollywood_modes[1];				\
	m.field += by;								\
	OK(!dpu_crtc_only_porch_differs(&hollywood_modes[0], &m));		\
} while (0)
	OTHER(clock, 1);
	OTHER(flags, 1);
	OTHER(htotal, 2);
	OTHER(hsync_start, 2);
	OTHER(vdisplay, 8);
	OTHER(vsync_end, 1);	/* sync and back porch */
	OTHER(vtotal, 1);	/* back porch */
}

int main(void)
{
	static const int rates[] = { 120, 90, 72 };
	static const u32 levels[] = { 0, 800, 1000, 1200 };
	static const u32 duties[] = { 80, 100 };	/* Sharp and BOE; JDI */
	const struct drm_display_mode *m0 = &hollywood_modes[0];

	EQ(ARRAY_SIZE(hollywood_modes), ARRAY_SIZE(rates));
	for (int i = 0; i < ARRAY_SIZE(rates); i++) {
		const struct drm_display_mode *m = &hollywood_modes[i];
		int vfp = m->vsync_start - m->vdisplay;
		double hz = m->clock * 1000.0 / m->htotal / m->vtotal;

		EQ(vfp, vendor_vfp(rates[i]));
		OK(hz > rates[i] - 0.02 && hz < rates[i] + 0.02);
		/* Only the front porch differs */
		EQ(m->clock, m0->clock);
		EQ(m->hdisplay, 1920);
		EQ(m->hsync_start, m0->hsync_start);
		EQ(m->hsync_end, m0->hsync_end);
		EQ(m->htotal, m0->htotal);
		EQ(m->vdisplay, 3664);
		EQ(m->vsync_end - m->vsync_start, 1);
		EQ(m->vtotal - m->vsync_end, 7);
		EQ(!!(m->type & DRM_MODE_TYPE_PREFERRED), i == 0);

		for (int j = 0; j < ARRAY_SIZE(levels) * ARRAY_SIZE(duties); j++) {
			u32 level = levels[j % ARRAY_SIZE(levels)], duty = duties[j / ARRAY_SIZE(levels)];
			u8 p[HOLLYWOOD_BL_PAYLOAD_LEN];
			u32 right, left, lit;

			hollywood_bl_payload(m, duty, level, p);
			vendor_strobe(vfp, duty, level, &right, &left, &lit);
			EQ(be16(&p[0]), right);
			EQ(be16(&p[2]), lit);
			EQ(be16(&p[8]), left);
			EQ(be16(&p[10]), lit);
			EQ(be16(&p[4]) | be16(&p[6]) | be16(&p[12]) | be16(&p[14]), 0);
			/* At most 1.2 times the duty, and never while the unit's own rows are written */
			OK(lit * 10000 <= 12 * duty * m->vtotal);
			OK(!lit_in(right, lit, m->vtotal, 8, 8 + 1832));
			OK(!lit_in(left, lit, m->vtotal, 8 + 1832, 8 + 3664));
			if (level)
				printf("%3d Hz (%.3f) vfp %4d vtotal %4d duty %3u level %4u: right %4u left %4u lit %3u\n",
				       rates[i], hz, vfp, m->vtotal, duty, level, right, left, lit);
		}
	}
	porch_changes();
	/* The 120 Hz timing's total, 3686 lines, stretched to 90 Hz */
	EQ(hollywood_modes[1].vtotal, 4914);
	printf("# panel-modes: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
