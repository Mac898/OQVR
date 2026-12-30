// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * SHA-256 (FIPS 180-4), for oqvr-store and for userspace/oqvr-usb. It runs over every byte of a backup, up to three
 * times, so it takes the processor's own instructions where there are any. They are optional in ARMv8, so the kernel is asked.
 */
#include "sha256.h"
#include <stdio.h>
#include <string.h>

static const uint32_t K[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static uint32_t ror(uint32_t v, int n)
{
	return v >> n | v << (32 - n);
}

static void blocks_c(uint32_t s[8], const uint8_t *p, size_t n)
{
	for (; n; n--, p += 64) {
		uint32_t a = s[0], b = s[1], c = s[2], d = s[3], e = s[4], f = s[5], g = s[6], h = s[7], w[64];

		for (int i = 0; i < 16; i++)
			w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
		for (int i = 16; i < 64; i++)
			w[i] = w[i - 16] + w[i - 7] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) +
			       (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
		for (int i = 0; i < 64; i++) {
			uint32_t t = h + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + (g ^ (e & (f ^ g))) + K[i] + w[i];
			uint32_t v = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));

			h = g, g = f, f = e, e = d + t;
			d = c, c = b, b = a, a = t + v;
		}
		s[0] += a, s[1] += b, s[2] += c, s[3] += d;
		s[4] += e, s[5] += f, s[6] += g, s[7] += h;
	}
}

#ifdef __aarch64__
#include <arm_neon.h>
#include <sys/auxv.h>

/* bit 6 of AT_HWCAP is "sha2" in /proc/cpuinfo (the kernel's asm/hwcap.h) */
#define HAS_SHA2	(1ul << 6)

__attribute__((target("+sha2")))
static void blocks_arm(uint32_t s[8], const uint8_t *p, size_t n)
{
	uint32x4_t abcd = vld1q_u32(s), efgh = vld1q_u32(s + 4), w[4];

	for (; n; n--, p += 64) {
		uint32x4_t abcd0 = abcd, efgh0 = efgh;

		for (int i = 0; i < 4; i++)
			w[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16 * i)));
		for (int i = 0; i < 16; i++) {		/* four rounds each; w holds the next 16 words, in a ring */
			uint32x4_t k = vaddq_u32(w[i % 4], vld1q_u32(K + 4 * i)), was = abcd;

			abcd = vsha256hq_u32(abcd, efgh, k);
			efgh = vsha256h2q_u32(efgh, was, k);
			if (i < 12)
				w[i % 4] = vsha256su1q_u32(vsha256su0q_u32(w[i % 4], w[(i + 1) % 4]), w[(i + 2) % 4], w[(i + 3) % 4]);
		}
		abcd = vaddq_u32(abcd, abcd0);
		efgh = vaddq_u32(efgh, efgh0);
	}
	vst1q_u32(s, abcd);
	vst1q_u32(s + 4, efgh);
}
#endif

static void blocks(uint32_t s[8], const uint8_t *p, size_t n)
{
#ifdef __aarch64__
	if (getauxval(AT_HWCAP) & HAS_SHA2) {
		blocks_arm(s, p, n);
		return;
	}
#endif
	blocks_c(s, p, n);
}

void sha256_init(struct sha256 *s)
{
	static const uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

	memcpy(s->h, h, sizeof(h));
	s->len = 0;
}

void sha256_add(struct sha256 *s, const void *data, size_t n)
{
	const uint8_t *p = data;
	size_t have = s->len % 64, k;

	s->len += n;
	if (have) {
		k = 64 - have < n ? 64 - have : n;
		memcpy(s->buf + have, p, k);
		if (have + k < 64)
			return;
		blocks(s->h, s->buf, 1);
		p += k;
		n -= k;
	}
	if (n >= 64)
		blocks(s->h, p, n / 64);
	if (n % 64)
		memcpy(s->buf, p + n / 64 * 64, n % 64);
}

void sha256_hex(struct sha256 *s, char out[65])
{
	uint64_t bits = s->len * 8;
	uint8_t end[72] = {0x80};
	size_t pad = (s->len % 64 < 56 ? 56 : 120) - s->len % 64;

	for (int i = 0; i < 8; i++)
		end[pad + i] = (uint8_t)(bits >> (56 - 8 * i));
	sha256_add(s, end, pad + 8);
	for (int i = 0; i < 8; i++)
		sprintf(out + 8 * i, "%08x", s->h[i]);
}
