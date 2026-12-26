// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Host test of volume.h and addon.h: canaries, the extent rules (FIEMAP flags too), the encryption policy rule,
 * SHA-256.
 * Build: cc -O2 -Wall -o test test.c
 */
#include <stdio.h>

#include "addon.h"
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

/* The runs behind an extent list, as the loader counts them */
static void runs(void)
{
	static struct vol_extent e[VOL_MAX_EXTENTS];
	struct vol_runs r = { .e = e, .max = VOL_MAX_EXTENTS };
	uint64_t n = VOL_MAX_BYTES / G;

	/* the largest volume in extents of half a group, every fourth group's run starting elsewhere */
	for (uint64_t i = 0; i < 2 * n; i++)
		vol_runs_add(&r, &(struct vol_extent){ i * G / 2, (i + i / 8 * 2) * G / 2, G / 2,
						       i == 2 * n - 1 ? VOL_FE_LAST : 0 });
	expect("runs: split extents are joined", r.n, n / 4);
	expect("runs: the largest volume passes", vol_extents_check(e, r.n, VOL_MAX_BYTES) == NULL, 1);
	r = (struct vol_runs){ .e = e, .max = VOL_MAX_EXTENTS };
	for (uint64_t i = 0; i < VOL_MAX_EXTENTS + 5; i++)
		vol_runs_add(&r, &(struct vol_extent){ i * G, i * 2 * G, G, 0 });
	expect("runs: past the limit still counted", r.n, VOL_MAX_EXTENTS + 5);
	expect("runs: only the limit kept", e[VOL_MAX_EXTENTS - 1].logical == (VOL_MAX_EXTENTS - 1) * G, 1);
	r = (struct vol_runs){ .e = e, .max = VOL_MAX_EXTENTS };
	vol_runs_add(&r, &(struct vol_extent){ 0, G, G, 0 });
	vol_runs_add(&r, &(struct vol_extent){ G, 2 * G, G, VOL_FE_UNWRITTEN });
	expect("runs: other flags are another run", r.n, 2);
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

static void sha256(void)
{
	static uint8_t a[1000000];
	struct addon_sha256 s;
	char h[65];

	addon_sha256_init(&s);
	addon_sha256_update(&s, (const uint8_t *)"abc", 3);
	addon_sha256_hex(&s, h);
	expect("sha256: abc", !strcmp(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), 1);
	addon_sha256_init(&s);
	addon_sha256_hex(&s, h);
	expect("sha256: empty", !strcmp(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), 1);
	memset(a, 'a', sizeof(a));
	addon_sha256_init(&s);
	for (size_t i = 0; i < sizeof(a); i += 4093)	/* odd pieces across block edges */
		addon_sha256_update(&s, a + i, sizeof(a) - i < 4093 ? sizeof(a) - i : 4093);
	addon_sha256_hex(&s, h);
	expect("sha256: a million a in pieces",
	       !strcmp(h, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"), 1);
	expect("sha256: hex form", addon_sha256_ok(h), 1);
	h[3] = 'A';
	expect("sha256: upper case refused", addon_sha256_ok(h), 0);
	expect("sha256: short refused", addon_sha256_ok("abc"), 0);
}

static void addon_extents(void)
{
	static struct vol_extent e[ADDON_MAX_EXTENTS + 1];
	uint64_t size = 3 * 4096 + 100;

	e[0] = (struct vol_extent){ 0, 4096 * 10, 8192, 0 };
	e[1] = (struct vol_extent){ 8192, 4096 * 99, 8192, VOL_FE_LAST };
	expect("addon extents: two runs cover a size off the block", addon_extents_check(e, 2, size) == NULL, 1);
	expect("addon extents: not covering", addon_extents_check(e, 2, 5 * 4096) == NULL, 0);
	e[1].logical = 12288;
	expect("addon extents: hole", addon_extents_check(e, 2, size) == NULL, 0);
	e[1].logical = 8192;
	e[1].flags |= VOL_FE_UNWRITTEN;
	expect("addon extents: unwritten refused", addon_extents_check(e, 2, size) == NULL, 0);
	e[1].flags = VOL_FE_LAST | VOL_FE_DATA_INLINE;
	expect("addon extents: inline refused", addon_extents_check(e, 2, size) == NULL, 0);
	e[1].flags = 0;
	expect("addon extents: last not marked", addon_extents_check(e, 2, size) == NULL, 0);
	e[1].flags = VOL_FE_LAST;
	e[1].physical += 512;
	expect("addon extents: device offset not block aligned", addon_extents_check(e, 2, size) == NULL, 0);
	for (unsigned int i = 0; i <= ADDON_MAX_EXTENTS; i++)
		e[i] = (struct vol_extent){ (uint64_t)i * 4096, (uint64_t)i * 8192, 4096,
					    i == ADDON_MAX_EXTENTS ? VOL_FE_LAST : 0 };
	expect("addon extents: 16385 extents refused",
	       addon_extents_check(e, ADDON_MAX_EXTENTS + 1, (uint64_t)(ADDON_MAX_EXTENTS + 1) * 4096) == NULL, 0);
	e[ADDON_MAX_EXTENTS - 1].flags = VOL_FE_LAST;
	expect("addon extents: 16384 extents pass",
	       addon_extents_check(e, ADDON_MAX_EXTENTS, (uint64_t)ADDON_MAX_EXTENTS * 4096) == NULL, 1);
}

/* 1 if @got is the reason @want (NULL: passes) */
static int why_is(const char *got, const char *want)
{
	return want ? got && !strcmp(got, want) : !got;
}

#define ENC	(VOL_FE_ENCODED | VOL_FE_DATA_ENCRYPTED)	/* every extent of an encrypted f2fs file */

/* The flag rule, through both checks: two extents, @f0 on the first and @f1 (with LAST) on the second */
static void flags_both(const char *what, uint32_t f0, uint32_t f1, const char *want)
{
	struct vol_extent v[2] = {
		{ 0, 1000 * G, 3 * G, f0 },
		{ 3 * G, 5000 * G, 2 * G, f1 | VOL_FE_LAST },
	};
	struct vol_extent a[2] = {
		{ 0, 4096 * 10, 8192, f0 },
		{ 8192, 4096 * 99, 8192, f1 | VOL_FE_LAST },
	};
	char line[128];

	snprintf(line, sizeof(line), "volume flags: %s", what);
	expect(line, why_is(vol_extents_check(v, 2, 5 * G), want), 1);
	snprintf(line, sizeof(line), "addon flags: %s", what);
	expect(line, why_is(addon_extents_check(a, 2, 16384), want), 1);
}

static void extent_flags(void)
{
	static const struct {
		uint32_t flag;		/* as the kernel reports it, with the flag it implies */
		const char *name, *why;
	} bad[] = {
		{ VOL_FE_DELALLOC | VOL_FE_UNKNOWN, "delayed allocation",
		  "an extent is not allocated yet (delayed allocation)" },
		{ VOL_FE_UNKNOWN, "unknown", "an extent's location is unknown" },
		{ VOL_FE_UNWRITTEN, "unwritten", "an extent is allocated but not written" },
		{ VOL_FE_DATA_INLINE | VOL_FE_NOT_ALIGNED, "inline", "an extent's data is inline with metadata" },
		{ VOL_FE_DATA_TAIL | VOL_FE_NOT_ALIGNED, "tail", "an extent's data shares a block with other files" },
		{ VOL_FE_NOT_ALIGNED, "not aligned", "an extent is not block aligned in the file system" },
		{ VOL_FE_SHARED, "shared", "an extent is shared with another file" },
	};
	const char *encoded = "an extent is encoded other than by the file's encryption";
	char what[96];

	expect("flag check: none passes", why_is(vol_extent_flags_check(0), NULL), 1);
	expect("flag check: ENCODED|DATA_ENCRYPTED passes", why_is(vol_extent_flags_check(ENC), NULL), 1);
	expect("flag check: DATA_ENCRYPTED alone passes",
	       why_is(vol_extent_flags_check(VOL_FE_DATA_ENCRYPTED), NULL), 1);
	expect("flag check: ENCODED alone refused", why_is(vol_extent_flags_check(VOL_FE_ENCODED), encoded), 1);
	flags_both("plain extents pass", 0, 0, NULL);
	flags_both("encrypted extents pass", ENC, ENC, NULL);
	flags_both("ENCODED alone on both refused", VOL_FE_ENCODED, VOL_FE_ENCODED, encoded);
	flags_both("ENCODED alone on the last refused", ENC, VOL_FE_ENCODED, encoded);
	flags_both("ENCODED alone on the first refused", VOL_FE_ENCODED, ENC, encoded);
	flags_both("DATA_ENCRYPTED on the other extent does not count", VOL_FE_DATA_ENCRYPTED, VOL_FE_ENCODED,
		   encoded);
	flags_both("plain then encrypted passes", 0, ENC, NULL);
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		snprintf(what, sizeof(what), "%s refused", bad[i].name);
		flags_both(what, 0, bad[i].flag, bad[i].why);
		snprintf(what, sizeof(what), "%s refused when encrypted", bad[i].name);
		flags_both(what, ENC, bad[i].flag | ENC, bad[i].why);
		snprintf(what, sizeof(what), "%s on the first of encrypted refused", bad[i].name);
		flags_both(what, bad[i].flag | ENC, ENC, bad[i].why);
		snprintf(what, sizeof(what), "%s with ENCODED alone refused", bad[i].name);
		flags_both(what, bad[i].flag | VOL_FE_ENCODED, 0, bad[i].why);
	}
}

int main(void)
{
	canaries();
	extents();
	runs();
	policies();
	sha256();
	addon_extents();
	extent_flags();
	printf("%s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
	return !!fails;
}
