/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The read-write volume's on-disk format, shared by oqvr-volume and its
 * tests. The volume is a whole number of 2 MiB groups (512 blocks of 4 KiB);
 * the first and last block of every group hold a canary, every other block is
 * free for Linux's filesystem. Little-endian:
 *
 *   0  magic "OQVRVOL1"     8  u32 version (1)   12 u32 which (0 first, 1 last)
 *   16 u64 group            24 u64 n_groups      32 nonce[16]
 *   48 u32 CRC-32C (Castagnoli, init ~0, final xor ~0) over the whole
 *      4096-byte block with this field zero
 *   52..4095 zero
 *
 * The loader and the Linux consumer check the same format.
 */
#ifndef OQVR_VOLUME_H
#define OQVR_VOLUME_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define VOL_BLOCK		4096u
#define VOL_GROUP_BLOCKS	512u
#define VOL_GROUP_BYTES		((uint64_t)VOL_BLOCK * VOL_GROUP_BLOCKS)
#define VOL_MIN_BYTES		(64ull << 20)
#define VOL_MAX_BYTES		(32ull << 30)
#define VOL_MAGIC		"OQVRVOL1"
#define VOL_CANARY_LEN		52u
#define VOL_CRC_OFF		48u

static inline void vol_put32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = v >> (8 * i);
}

static inline void vol_put64(uint8_t *p, uint64_t v)
{
	for (int i = 0; i < 8; i++)
		p[i] = v >> (8 * i);
}

static inline uint32_t vol_get32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint64_t vol_get64(const uint8_t *p)
{
	return vol_get32(p) | (uint64_t)vol_get32(p + 4) << 32;
}

static inline uint32_t vol_crc32c_update(uint32_t crc, const uint8_t *p, size_t n)
{
	static uint32_t table[256];

	if (!table[1]) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;

			for (int k = 0; k < 8; k++)
				c = c & 1 ? (c >> 1) ^ 0x82F63B78u : c >> 1;
			table[i] = c;
		}
	}
	while (n--)
		crc = table[(crc ^ *p++) & 0xff] ^ (crc >> 8);
	return crc;
}

/* CRC-32C of a canary block with its CRC field taken as zero */
static inline uint32_t vol_canary_crc(const uint8_t *blk)
{
	static const uint8_t zero[4];
	uint32_t crc = ~0u;

	crc = vol_crc32c_update(crc, blk, VOL_CRC_OFF);
	crc = vol_crc32c_update(crc, zero, 4);
	crc = vol_crc32c_update(crc, blk + VOL_CRC_OFF + 4, VOL_BLOCK - VOL_CRC_OFF - 4);
	return ~crc;
}

static inline void vol_canary_make(uint8_t *blk, uint32_t which, uint64_t group,
				   uint64_t n_groups, const uint8_t *nonce)
{
	memset(blk, 0, VOL_BLOCK);
	memcpy(blk, VOL_MAGIC, 8);
	vol_put32(blk + 8, 1);
	vol_put32(blk + 12, which);
	vol_put64(blk + 16, group);
	vol_put64(blk + 24, n_groups);
	memcpy(blk + 32, nonce, 16);
	vol_put32(blk + VOL_CRC_OFF, vol_canary_crc(blk));
}

static inline int vol_canary_ok(const uint8_t *blk, uint32_t which, uint64_t group,
				uint64_t n_groups, const uint8_t *nonce)
{
	for (size_t i = VOL_CANARY_LEN; i < VOL_BLOCK; i++)
		if (blk[i])
			return 0;
	return !memcmp(blk, VOL_MAGIC, 8) && vol_get32(blk + 8) == 1 &&
		vol_get32(blk + 12) == which && vol_get64(blk + 16) == group &&
		vol_get64(blk + 24) == n_groups && !memcmp(blk + 32, nonce, 16) &&
		vol_get32(blk + VOL_CRC_OFF) == vol_canary_crc(blk);
}

/* One FIEMAP extent as the check needs it (bytes) */
struct vol_extent {
	uint64_t logical, physical, length;
	uint32_t flags;		/* FIEMAP_EXTENT_* */
};

#define VOL_FE_LAST		0x00000001u
#define VOL_FE_UNKNOWN		0x00000002u
#define VOL_FE_DELALLOC		0x00000004u
#define VOL_FE_ENCODED		0x00000008u
#define VOL_FE_NOT_ALIGNED	0x00000100u
#define VOL_FE_DATA_INLINE	0x00000200u
#define VOL_FE_DATA_TAIL	0x00000400u
#define VOL_FE_UNWRITTEN	0x00000800u
#define VOL_FE_SHARED		0x00002000u

/*
 * The file's extents as the loader will need them: they cover [0, size)
 * from 0 without holes or overlaps, are allocated and written (no unknown,
 * delayed, unwritten, inline, tail or shared extent), and every extent starts
 * and ends on a group boundary of the file, so every group is one physical run
 * that starts and ends with a canary. NULL if they pass, else why not.
 */
static inline const char *vol_extents_check(const struct vol_extent *e, unsigned int n,
					    uint64_t size)
{
	const uint32_t bad = VOL_FE_UNKNOWN | VOL_FE_DELALLOC | VOL_FE_ENCODED |
		VOL_FE_NOT_ALIGNED | VOL_FE_DATA_INLINE | VOL_FE_DATA_TAIL |
		VOL_FE_UNWRITTEN | VOL_FE_SHARED;
	uint64_t next = 0;

	if (!n)
		return "no extents";
	for (unsigned int i = 0; i < n; i++) {
		if (e[i].flags & bad)
			return "an extent is not plain written data";
		if (e[i].logical != next)
			return "a hole or overlap in the file";
		if (!e[i].length || e[i].length % VOL_GROUP_BYTES ||
		    e[i].logical % VOL_GROUP_BYTES)
			return "an extent does not start and end on a 2 MiB group";
		if (e[i].physical % VOL_BLOCK)
			return "an extent is not block aligned on the device";
		next = e[i].logical + e[i].length;
	}
	if (next != size)
		return "the extents do not cover the file";
	if (!(e[n - 1].flags & VOL_FE_LAST))
		return "the last extent is not marked last";
	return NULL;
}

#endif
