// SPDX-License-Identifier: GPL-2.0
/*
 * Host test of the handoff consumer's volume checks (drivers/misc/quest2-handoff-vol.h,
 * compiled unchanged with a small shim) against the app's volume format (apk/volume/volume.h):
 * canary mismatches refuse, layout and overlap rules, and the write ranges leave every canary out.
 *
 *   kernel/tests/handoff-vol/run.sh KSRC     KSRC: a kernel tree with the series applied
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "volume.h"	/* the app's side of the format */

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#define get_unaligned_le32(p) vol_get32((const uint8_t *)(p))
#define get_unaligned_le64(p) vol_get64((const uint8_t *)(p))
static inline u32 crc32c(u32 crc, const void *p, size_t n)
{
	return vol_crc32c_update(crc, p, n);
}
static inline void *memchr_inv(const void *p, int c, size_t n)
{
	const u8 *b = p;

	for (size_t i = 0; i < n; i++)
		if (b[i] != (u8)c)
			return (void *)(b + i);
	return NULL;
}
static inline void sort(void *base, size_t num, size_t size,
			int (*cmp)(const void *, const void *), void *swap)
{
	(void)swap;
	qsort(base, num, size, cmp);
}

#include "quest2-handoff-vol.h"	/* the consumer's side, unchanged */

static int fails;

static void expect(const char *what, int got, int want)
{
	printf("%-66s %s\n", what, got == want ? "ok" : "FAIL");
	fails += got != want;
}

static void put_ext(u8 *e, u32 lblk, u32 pblk, u32 len)
{
	vol_put32(e, lblk);
	vol_put32(e + 4, pblk);
	vol_put32(e + 8, len);
}

static void canaries(void)
{
	static u8 b[QH_VOL_BLOCK];
	u8 nonce[16], other[16];

	for (int i = 0; i < 16; i++)
		nonce[i] = 0xa0 + i;
	memcpy(other, nonce, 16);
	other[0] ^= 0x80;
	vol_canary_make(b, 1, 42, 6144, nonce);
	expect("app canary passes the consumer's check", qh_vol_canary_ok(b, 1, 42, 6144, nonce), 1);
	expect("canary mismatch: first vs last", qh_vol_canary_ok(b, 0, 42, 6144, nonce), 0);
	expect("canary mismatch: shifted group", qh_vol_canary_ok(b, 1, 43, 6144, nonce), 0);
	expect("canary mismatch: other volume size", qh_vol_canary_ok(b, 1, 42, 6143, nonce), 0);
	expect("canary mismatch: other nonce (an older volume)", qh_vol_canary_ok(b, 1, 42, 6144, other), 0);
	b[2000] = 1;
	expect("canary mismatch: garbage in the tail", qh_vol_canary_ok(b, 1, 42, 6144, nonce), 0);
	b[2000] = 0;
	b[49] ^= 1;
	expect("canary mismatch: bad CRC", qh_vol_canary_ok(b, 1, 42, 6144, nonce), 0);
	b[49] ^= 1;
	for (unsigned int i = 0; i < QH_VOL_BLOCK; i++)
		b[i] = (u8)(i * 131 + 7);	/* what a wrong key, IV or block decrypts to */
	expect("canary mismatch: random block", qh_vol_canary_ok(b, 1, 42, 6144, nonce), 0);
}

static void layout(void)
{
	struct qh_vol_trailer t = { .group_blocks = 512, .n_groups = 4 };
	u8 ext[3 * 12];

	put_ext(ext, 0, 10240, 1024);
	put_ext(ext + 12, 1024, 90112, 1024);
	expect("layout: whole groups pass", qh_vol_layout_ok(ext, 2, 2048, &t), 1);
	expect("layout: block count differs from groups", qh_vol_layout_ok(ext, 2, 2047, &t), 0);
	t.group_blocks = 256;
	expect("layout: other group size refused", qh_vol_layout_ok(ext, 2, 2048, &t), 0);
	t.group_blocks = 512;
	put_ext(ext, 0, 10240, 1000);
	put_ext(ext + 12, 1000, 90112, 1048);
	expect("layout: extent boundary inside a group refused", qh_vol_layout_ok(ext, 2, 2048, &t), 0);
	put_ext(ext, 0, 10240, 512);
	put_ext(ext + 12, 512, 20000, 512);
	put_ext(ext + 24, 1024, 30000, 1024);
	t.n_groups = 2;
	expect("layout: more extents than groups refused", qh_vol_layout_ok(ext, 3, 1024, &t), 0);
	t.n_groups = 0;
	expect("layout: zero groups refused", qh_vol_layout_ok(ext, 0, 0, &t), 0);
}

static void disjoint(void)
{
	u64 r[4];

	r[0] = (u64)100 << 32 | 10;
	r[1] = (u64)110 << 32 | 5;
	r[2] = (u64)50 << 32 | 50;
	expect("disjoint: touching ranges pass", qh_ranges_disjoint(r, 3), 1);
	r[0] = (u64)100 << 32 | 10;
	r[1] = (u64)109 << 32 | 5;
	r[2] = (u64)50 << 32 | 50;
	expect("disjoint: one block shared refused", qh_ranges_disjoint(r, 3), 0);
	r[0] = (u64)100 << 32 | 10;
	r[1] = (u64)100 << 32 | 10;
	expect("disjoint: the same range twice refused", qh_ranges_disjoint(r, 2), 0);
	r[0] = (u64)0 << 32 | 1000;
	r[1] = (u64)500 << 32 | 1;
	expect("disjoint: a range inside another refused", qh_ranges_disjoint(r, 2), 0);
	r[0] = (u64)0xfffffff0u << 32 | 0x10;
	r[1] = (u64)0 << 32 | 1;
	expect("disjoint: range at the top of the 32-bit space", qh_ranges_disjoint(r, 2), 1);
}

/* The consumer reads exactly the blocks the app writes canaries to, in the app's order */
static void canary_blocks(void)
{
	u32 groups = (90ull << 30) / VOL_GROUP_BYTES, bad = 0;

	for (u32 i = 0; i < groups * 2; i++)
		bad += qh_vol_canary_block(i) !=
		       (i / 2 * VOL_GROUP_BYTES + (i % 2 ? VOL_GROUP_BYTES - VOL_BLOCK : 0)) / VOL_BLOCK;
	expect("canary blocks: the first and last of every group", bad, 0);
}

static void write_ranges(void)
{
	u64 start[8], len[8];
	u8 ext[2 * 12];
	u32 n, i;
	int canary_hit = 0;

	put_ext(ext, 0, 10240, 1024);	/* groups 0, 1 */
	put_ext(ext + 12, 1024, 90112, 512);	/* group 2 */
	n = qh_vol_write_ranges(ext, 2, start, len, 8);
	expect("write ranges: one per group", n, 3);
	expect("write ranges: group 0 starts after its first canary", start[0] == 10241 && len[0] == 510, 1);
	expect("write ranges: group 1 likewise", start[1] == 10241 + 512 && len[1] == 510, 1);
	expect("write ranges: group 2 on the second extent", start[2] == 90113 && len[2] == 510, 1);
	for (i = 0; i < n; i++) {
		/* every canary block: pblk of group start and group start + 511 */
		u64 g0[3] = { 10240, 10752, 90112 };

		for (u32 k = 0; k < 3; k++)
			if ((g0[k] >= start[i] && g0[k] < start[i] + len[i]) ||
			    (g0[k] + 511 >= start[i] && g0[k] + 511 < start[i] + len[i]))
				canary_hit = 1;
	}
	expect("write ranges: no canary block is writable", canary_hit, 0);
	expect("write ranges: too many groups for the array gives 0", qh_vol_write_ranges(ext, 2, start, len, 2), 0);
}

/* The largest volume the loader maps, in the most extents one file may have */
static void largest(void)
{
	u32 groups = (90ull << 30) / VOL_GROUP_BYTES, per = groups / VOL_MAX_EXTENTS + 1, left = groups, n = 0, at = 0;
	struct qh_vol_trailer t = { .group_blocks = 512, .n_groups = groups };
	u64 *start = calloc(groups, sizeof(*start)), *len = calloc(groups, sizeof(*len));
	u64 *r = calloc(VOL_MAX_EXTENTS, sizeof(*r)), sum = 0;
	u8 *ext = calloc(VOL_MAX_EXTENTS, 12);

	if (!start || !len || !r || !ext)
		exit(2);
	for (; left; n++) {
		/* as many groups an extent as leaves one for each of the others; a free group between two */
		u32 g = left - (VOL_MAX_EXTENTS - n - 1) < per ? left - (VOL_MAX_EXTENTS - n - 1) : per;

		put_ext(ext + n * 12, (groups - left) * 512, at, g * 512);
		r[n] = (u64)at << 32 | g * 512;
		at += (g + 1) * 512;
		left -= g;
	}
	expect("largest: in the most extents", n, VOL_MAX_EXTENTS);
	expect("largest: layout passes", qh_vol_layout_ok(ext, n, groups * 512, &t), 1);
	expect("largest: disjoint", qh_ranges_disjoint(r, n), 1);
	expect("largest: a write range per group", qh_vol_write_ranges(ext, n, start, len, groups), groups);
	for (u32 i = 0; i < groups; i++)
		sum += len[i];
	expect("largest: every block but the canaries", sum == (u64)groups * 510, 1);
	free(start);
	free(len);
	free(r);
	free(ext);
}

int main(void)
{
	canaries();
	layout();
	disjoint();
	canary_blocks();
	write_ranges();
	largest();
	printf("%s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
	return !!fails;
}
