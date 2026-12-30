// SPDX-License-Identifier: GPL-3.0-or-later
/* The sums that Android's partitions carry: SHA-1 and SHA-256 in hash trees, CRC-32C in journals, CRC-32 in the
 * partition table. They find damage and mixtures of versions; they are not proof against somebody who forges. */
#include "parts.h"
#include <string.h>

static uint32_t rol(uint32_t v, int n) { return v << n | v >> (32 - n); }
static uint32_t ror(uint32_t v, int n) { return v >> n | v << (32 - n); }

static void sha1_block(uint32_t *h, const uint8_t *p)
{
	uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], t;

	for (int i = 0; i < 80; i++)
		w[i] = i < 16 ? be32(p + 4 * i) : rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	for (int i = 0; i < 80; i++) {
		t = i < 20 ? (b & c) + (~b & d) + 0x5a827999 : i < 40 ? (b ^ c ^ d) + 0x6ed9eba1 :
		    i < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8f1bbcdc : (b ^ c ^ d) + 0xca62c1d6;
		t += rol(a, 5) + e + w[i];
		e = d, d = c, c = rol(b, 30), b = a, a = t;
	}
	h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
}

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

static void sha256_block(uint32_t *h, const uint8_t *p)
{
	uint32_t w[64], v[8], t1, t2;

	for (int i = 0; i < 64; i++)
		w[i] = i < 16 ? be32(p + 4 * i) :
		       w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) +
		       w[i - 7] + (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
	memcpy(v, h, sizeof(v));
	for (int i = 0; i < 64; i++) {
		t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
		t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
		memmove(v + 1, v, 7 * sizeof(*v));
		v[4] += t1;
		v[0] = t1 + t2;
	}
	for (int i = 0; i < 8; i++)
		h[i] += v[i];
}

/* Both sums take blocks of 64 bytes and end alike */
static void sum(void (*block)(uint32_t *, const uint8_t *), uint32_t *h, int words,
		const uint8_t *a, size_t na, const uint8_t *b, size_t nb, uint8_t *out)
{
	uint8_t buf[64];
	size_t have = 0, total = na + nb;

	for (int part = 0; part < 2; part++) {
		const uint8_t *p = part ? b : a;
		size_t n = part ? nb : na;

		while (n) {
			size_t k = 64 - have < n ? 64 - have : n;

			if (!have && n >= 64) {
				block(h, p);
				k = 64;
			} else {
				memcpy(buf + have, p, k);
				have += k;
				if (have == 64) {
					block(h, buf);
					have = 0;
				}
			}
			p += k;
			n -= k;
		}
	}
	buf[have++] = 0x80;
	if (have > 56) {
		memset(buf + have, 0, 64 - have);
		block(h, buf);
		have = 0;
	}
	memset(buf + have, 0, 56 - have);
	for (int i = 0; i < 8; i++)
		buf[56 + i] = (uint8_t)((uint64_t)total * 8 >> (56 - 8 * i));
	block(h, buf);
	for (int i = 0; i < 4 * words; i++)
		out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
}

void sha1(const void *a, size_t na, const void *b, size_t nb, uint8_t out[20])
{
	uint32_t h[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};

	sum(sha1_block, h, 5, a, na, b, nb, out);
}

void sha256(const void *a, size_t na, const void *b, size_t nb, uint8_t out[32])
{
	uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

	sum(sha256_block, h, 8, a, na, b, nb, out);
}

static uint32_t crc(uint32_t poly, uint32_t c, const uint8_t *p, size_t n)
{
	while (n--) {
		c ^= *p++;
		for (int i = 0; i < 8; i++)
			c = c >> 1 ^ (poly & -(c & 1));
	}
	return c;
}

uint32_t crc32c(uint32_t c, const void *p, size_t n) { return crc(0x82f63b78, c, p, n); }
uint32_t crc32(const void *p, size_t n) { return ~crc(0xedb88320, ~0u, p, n); }
