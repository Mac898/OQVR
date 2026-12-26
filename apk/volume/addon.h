/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The read-only add-on image's pure parts, shared by oqvr-volume and its host test: SHA-256 and the extent rules
 * the loader's file record needs.
 */
#ifndef OQVR_ADDON_H
#define OQVR_ADDON_H

#include <stdint.h>
#include <string.h>

#include "volume.h"

#define ADDON_MAX_BYTES		(2ull << 30)	/* the loader's limit */
#define ADDON_MAX_EXTENTS	VOL_MAX_EXTENTS	/* one file record's limit in the handoff consumer */
#define ADDON_MAGIC		"hsqs"		/* a squashfs superblock, little-endian */

struct addon_sha256 {
	uint32_t h[8];
	uint64_t len;
	uint8_t buf[64];
	size_t n;
};

static const uint32_t addon_k[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static inline uint32_t addon_ror(uint32_t x, int n)
{
	return (x >> n) | (x << (32 - n));
}

static inline void addon_sha256_block(struct addon_sha256 *s, const uint8_t *p)
{
	uint32_t w[64], a, b, c, d, e, f, g, h;

	for (int i = 0; i < 16; i++)
		w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 |
		       p[4 * i + 3];
	for (int i = 16; i < 64; i++)
		w[i] = w[i - 16] + (addon_ror(w[i - 15], 7) ^ addon_ror(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] +
		       (addon_ror(w[i - 2], 17) ^ addon_ror(w[i - 2], 19) ^ (w[i - 2] >> 10));
	a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
	for (int i = 0; i < 64; i++) {
		uint32_t t1 = h + (addon_ror(e, 6) ^ addon_ror(e, 11) ^ addon_ror(e, 25)) + ((e & f) ^ (~e & g)) +
			      addon_k[i] + w[i];
		uint32_t t2 = (addon_ror(a, 2) ^ addon_ror(a, 13) ^ addon_ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));

		h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
	}
	s->h[0] += a, s->h[1] += b, s->h[2] += c, s->h[3] += d;
	s->h[4] += e, s->h[5] += f, s->h[6] += g, s->h[7] += h;
}

static inline void addon_sha256_init(struct addon_sha256 *s)
{
	static const uint32_t iv[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
					0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };

	memcpy(s->h, iv, sizeof(iv));
	s->len = 0;
	s->n = 0;
}

static inline void addon_sha256_update(struct addon_sha256 *s, const uint8_t *p, size_t n)
{
	s->len += n;
	while (n) {
		size_t k = 64 - s->n < n ? 64 - s->n : n;

		memcpy(s->buf + s->n, p, k);
		s->n += k;
		p += k;
		n -= k;
		if (s->n == 64) {
			addon_sha256_block(s, s->buf);
			s->n = 0;
		}
	}
}

/* The digest as 64 lower-case hex digits and a NUL */
static inline void addon_sha256_hex(struct addon_sha256 *s, char out[65])
{
	static const char x[] = "0123456789abcdef";
	uint64_t bits = s->len * 8;
	uint8_t pad = 0x80, len[8];

	addon_sha256_update(s, &pad, 1);
	pad = 0;
	while (s->n != 56)
		addon_sha256_update(s, &pad, 1);
	for (int i = 0; i < 8; i++)
		len[i] = (uint8_t)(bits >> (56 - 8 * i));
	addon_sha256_update(s, len, 8);
	for (int i = 0; i < 32; i++) {
		uint8_t b = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));

		out[2 * i] = x[b >> 4];
		out[2 * i + 1] = x[b & 15];
	}
	out[64] = 0;
}

/* 1 if @s is exactly 64 lower-case hex digits */
static inline int addon_sha256_ok(const char *s)
{
	if (strlen(s) != 64)
		return 0;
	for (int i = 0; i < 64; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
			return 0;
	return 1;
}

/*
 * The image's extents as the loader will map them: they cover [0, size) from 0 without holes or overlaps, are
 * plain written data (no unknown, delayed, unwritten, inline, tail or shared extent; encoded only by the file's
 * encryption: vol_extent_flags_check), are block aligned on the device, and number at most ADDON_MAX_EXTENTS. NULL
 * if they pass, else why not.
 */
static inline const char *addon_extents_check(const struct vol_extent *e, unsigned int n, uint64_t size)
{
	const char *why;
	uint64_t next = 0;

	if (!n)
		return "no extents";
	if (n > ADDON_MAX_EXTENTS)
		return "more extents than the loader maps for one file";
	for (unsigned int i = 0; i < n; i++) {
		why = vol_extent_flags_check(e[i].flags);
		if (why)
			return why;
		if (e[i].logical != next)
			return "a hole or overlap in the file";
		if (!e[i].length || e[i].logical % VOL_BLOCK || e[i].physical % VOL_BLOCK)
			return "an extent is not block aligned";
		next = e[i].logical + e[i].length;
	}
	if (next < size)
		return "the extents do not cover the file";
	if (!(e[n - 1].flags & VOL_FE_LAST))
		return "the last extent is not marked last";
	return NULL;
}

#endif
