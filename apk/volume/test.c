// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Host test of volume.h: canaries, the extent rules and the encryption policy rule.
 * Build: cc -O2 -Wall -o test test.c
 */
#include <stdio.h>

#include "volume.h"

static int fails;

static void expect(const char *what, int got, int want)
{
	printf("%-64s %s\n", what, got == want ? "ok" : "FAIL");
	fails += got != want;
}

static const uint8_t nonce[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };

static void canaries(void)
{
	static uint8_t b[VOL_BLOCK];
	uint8_t other[16];

	vol_canary_make(b, 0, 7, 100, nonce);
	expect("canary: round trip", vol_canary_ok(b, 0, 7, 100, nonce), 1);
	expect("canary: wrong which", vol_canary_ok(b, 1, 7, 100, nonce), 0);
	expect("canary: wrong group", vol_canary_ok(b, 0, 8, 100, nonce), 0);
	expect("canary: wrong group count", vol_canary_ok(b, 0, 7, 101, nonce), 0);
	memcpy(other, nonce, 16);
	other[15] ^= 1;
	expect("canary: wrong nonce", vol_canary_ok(b, 0, 7, 100, other), 0);
	for (size_t i = 0; i < VOL_BLOCK; i += 97) {
		int ok;

		b[i] ^= 0x40;
		ok = vol_canary_ok(b, 0, 7, 100, nonce);
		b[i] ^= 0x40;
		if (ok) {
			expect("canary: a flipped bit is caught", 0, 1);
			return;
		}
	}
	expect("canary: every sampled flipped bit is caught", 1, 1);
	b[4095] = 1;
	vol_put32(b + VOL_CRC_OFF, vol_canary_crc(b));
	expect("canary: nonzero tail refused even with a good CRC", vol_canary_ok(b, 0, 7, 100, nonce), 0);
	memset(b, 0, sizeof(b));
	expect("canary: zero block refused", vol_canary_ok(b, 0, 0, 1, nonce), 0);
	/* CRC-32C check value of "123456789" */
	expect("crc32c: check value", ~vol_crc32c_update(~0u, (const uint8_t *)"123456789", 9) == 0xE3069283u, 1);
}

#define G VOL_GROUP_BYTES

static void extents(void)
{
	struct vol_extent e[4];

	e[0] = (struct vol_extent){ 0, 1000 * G, 3 * G, 0 };
	e[1] = (struct vol_extent){ 3 * G, 5000 * G + 4096 * 3, 2 * G, VOL_FE_LAST };
	expect("extents: two whole-group runs pass", vol_extents_check(e, 2, 5 * G) == NULL, 1);
	expect("extents: not covering the size", vol_extents_check(e, 2, 6 * G) == NULL, 0);
	expect("extents: none", vol_extents_check(e, 0, 5 * G) == NULL, 0);
	e[1].logical = 3 * G + 4096;
	expect("extents: hole", vol_extents_check(e, 2, 5 * G + 4096) == NULL, 0);
	e[1].logical = 2 * G;
	expect("extents: overlap", vol_extents_check(e, 2, 4 * G) == NULL, 0);
	e[1].logical = 3 * G;
	e[0].length = 3 * G - 4096;
	e[1].logical = 3 * G - 4096;
	expect("extents: boundary inside a group", vol_extents_check(e, 2, 5 * G - 4096) == NULL, 0);
	e[0].length = 3 * G;
	e[1].logical = 3 * G;
	e[1].flags |= VOL_FE_UNWRITTEN;
	expect("extents: unwritten refused", vol_extents_check(e, 2, 5 * G) == NULL, 0);
	e[1].flags = VOL_FE_LAST | VOL_FE_DELALLOC;
	expect("extents: delayed allocation refused", vol_extents_check(e, 2, 5 * G) == NULL, 0);
	e[1].flags = 0;
	expect("extents: last not marked", vol_extents_check(e, 2, 5 * G) == NULL, 0);
	e[1].flags = VOL_FE_LAST;
	e[1].physical += 512;
	expect("extents: device offset not block aligned", vol_extents_check(e, 2, 5 * G) == NULL, 0);
}

static void policies(void)
{
	const struct vol_policy app = { 0, 127, 4, 0x02, { 1, 2, 3, 4, 5, 6, 7, 8 } };
	struct vol_policy p = app;

	expect("policy: /data/app's passes", vol_policy_check(&p, &app) == NULL, 1);
	p.key[7] ^= 1;
	expect("policy: another key refused", vol_policy_check(&p, &app) == NULL, 0);
	p = app;
	p.version = 2;
	expect("policy: v2 refused", vol_policy_check(&p, &app) == NULL, 0);
	p = app;
	p.contents = 1;
	expect("policy: software AES-256-XTS contents refused", vol_policy_check(&p, &app) == NULL, 0);
	p = app;
	p.flags = 0x04;
	expect("policy: a flag beyond padding refused", vol_policy_check(&p, &app) == NULL, 0);
	p = app;
	expect("policy: refused when /data/app's own is unknown",
	       vol_policy_check(&p, &(struct vol_policy){ 0, 1, 4, 0, { 0 } }) == NULL, 0);
}

int main(void)
{
	canaries();
	extents();
	policies();
	printf("%s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
	return !!fails;
}
