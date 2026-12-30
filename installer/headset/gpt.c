// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The partition table of the unit that holds userdata: read, planned, written, repaired.
 *
 * The table has two copies, the first at the unit's start and the second at its end, each a header and the entries,
 * both with a CRC32 (UEFI specification, "GUID Partition Table"). The rule for every write here: one copy is touched
 * only after the other one was read back from the storage and is right. So a cut leaves at least one usable copy, and
 * `repair` makes the other from it.
 *
 * Only a table that is exactly as expected is changed: the nine names below in this order, twelve entries, userdata up
 * to the last usable block, the other three entries empty or ours. A slot switch changes the marks (attributes, types)
 * of entries before userdata; those are kept as found and not checked.
 */
#define _GNU_SOURCE
#include "store.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

#define SYSTEM	(GIB / BLOCK)		/* one system partition */
#define ALIGN	(MIB / BLOCK)
/*
 * What Android keeps at least. The hazard is an Android that has no room to start or to update itself, after its data
 * is gone. The number is a proposal until it was tried on a headset.
 */
#define ANDROID_MIN	(16 * GIB / BLOCK)

/* Source: the partition table of a Quest 2, read on the headset */
static const char *const stock[] = {"ssd", "persist", "misc", "frp", "xros_a", "super", "xros_b", "metadata", "userdata"};
/* No _a or _b at the end, and no name the bootloader acts on: it would take them for its own */
static const char *const ours[] = {"oqvr_sys1", "oqvr_sys2", "oqvr_state"};
#define N_STOCK	9u
#define N_ALL	12u

/* Types as they lie in the table: Linux data (both systems), LUKS (the state) */
static const uint8_t type_linux[16] = {0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84, 0x72, 0x47, 0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47, 0x7d, 0xe4};
static const uint8_t type_luks[16] = {0xcb, 0x7c, 0x7d, 0xca, 0xed, 0x63, 0xc9, 0x4d, 0x86, 0x1c, 0x17, 0x42, 0x53, 0x60, 0x59, 0xcc};

bool part_is_ours(const char *name)
{
	return !strcmp(name, ours[0]) || !strcmp(name, ours[1]) || !strcmp(name, ours[2]);
}

static void entries_parse(struct table *t)
{
	for (uint32_t i = 0; i < t->n; i++) {
		const uint8_t *e = t->raw + i * ENTRY;
		struct part *p = &t->p[i];

		memset(p, 0, sizeof(*p));
		if (all_zero(e, 16))
			continue;
		p->start = le64(e + 32);
		p->count = le64(e + 40) - p->start + 1;
		for (int k = 0; k < 36 && (e[56 + 2 * k] || e[57 + 2 * k]); k++)
			p->name[k] = e[57 + 2 * k] || e[56 + 2 * k] <= ' ' || e[56 + 2 * k] > 126 ? '?' : (char)e[56 + 2 * k];
	}
}

#define FAIL(...) do { snprintf(c->bad, sizeof(c->bad), __VA_ARGS__); return; } while (0)

/* Reads and checks one copy: all that is needed to rely on it, for any unit. What unit 0 must hold is in kind_of */
static void copy_read(const struct unit *u, int second, struct copy *c)
{
	uint64_t at = second ? u->blocks - 1 : 1, other = second ? 1 : u->blocks - 1, size;
	uint8_t *h = c->header, bare[92], *b;
	struct table *t = &c->t;

	memset(c, 0, sizeof(*c));
	unit_read(u, at, h, 1);
	if (memcmp(h, "EFI PART", 8))
		FAIL("no table");
	if (le32(h + 8) != 0x10000 || le32(h + 12) != sizeof(bare))
		FAIL("another kind of header");
	memcpy(bare, h, sizeof(bare));
	memset(bare + 16, 0, 4);
	if (crc32_of(bare, sizeof(bare)) != le32(h + 16))
		FAIL("the header's sum is wrong");
	if (le32(h + 20) || !all_zero(h + sizeof(bare), BLOCK - sizeof(bare)))
		FAIL("data in the header's reserved part");
	if (le64(h + 24) != at || le64(h + 32) != other)
		FAIL("made for a unit of another size");
	t->first = le64(h + 40);
	t->last = le64(h + 48);
	memcpy(t->guid, h + 56, 16);
	c->array = le64(h + 72);
	t->n = le32(h + 80);
	if (!t->n || t->n > MAX_ENTRIES || le32(h + 84) != ENTRY)
		FAIL("%u entries of %u bytes", t->n, le32(h + 84));
	size = (t->n * ENTRY + BLOCK - 1) / BLOCK;
	if (t->first < 2 + size || t->last < t->first || t->last >= u->blocks - 1 ||
	    (second ? c->array <= t->last || c->array > at - size
		    : c->array < 2 || c->array > t->first || size > t->first - c->array))
		FAIL("the header's places do not fit together");
	c->header_ok = true;
	b = xmalloc(size * BLOCK);
	unit_read(u, c->array, b, size);
	memcpy(t->raw, b, t->n * ENTRY);
	free(b);
	if (crc32_of(t->raw, t->n * ENTRY) != le32(h + 88))
		FAIL("the entries' sum is wrong");
	entries_parse(t);
	for (uint32_t i = 0; i < t->n; i++) {
		const uint8_t *e = t->raw + i * ENTRY;
		const struct part *p = &t->p[i];

		if (all_zero(e, 16))
			continue;
		if (le64(e + 32) < t->first || le64(e + 40) > t->last || le64(e + 40) < le64(e + 32))
			FAIL("entry %u lies outside", i + 1);
		for (uint32_t k = 0; k < i; k++)
			if (t->p[k].count && p->start < t->p[k].start + t->p[k].count && t->p[k].start < p->start + p->count)
				FAIL("entries %u and %u overlap", k + 1, i + 1);
	}
}

static bool same_table(const struct table *a, const struct table *b)
{
	return a->n == b->n && a->first == b->first && a->last == b->last && !memcmp(a->guid, b->guid, 16) &&
	       !memcmp(a->raw, b->raw, a->n * ENTRY);
}

#define FOREIGN(...) do { snprintf(why, 128, __VA_ARGS__); return T_FOREIGN; } while (0)

static enum kind kind_of(const struct table *t, char why[128])
{
	uint64_t end = t->first;

	if (t->n != N_ALL)
		FOREIGN("%u entries, not %u", t->n, N_ALL);
	for (uint32_t i = 0; i < N_STOCK; i++) {
		if (strcmp(t->p[i].name, stock[i]))
			FOREIGN("entry %u is '%s', not '%s'", i + 1, t->p[i].name, stock[i]);
		if (t->p[i].start < end)
			FOREIGN("'%s' is out of order", stock[i]);
		end = t->p[i].start + t->p[i].count;
	}
	if (all_zero(t->raw + N_STOCK * ENTRY, (N_ALL - N_STOCK) * ENTRY)) {
		if (end != t->last + 1)
			FOREIGN("userdata ends at block %llu, not %llu", U(end - 1), U(t->last));
		return T_STOCK;
	}
	for (uint32_t i = 0; i < 3; i++) {
		const struct part *p = &t->p[N_STOCK + i];

		if (strcmp(p->name, ours[i]))
			FOREIGN("entry %u is '%s'", N_STOCK + i + 1, p->name);
		if (p->start != end || (i < 2 && p->count != SYSTEM))
			FOREIGN("'%s' has another place or size", ours[i]);
		end = p->start + p->count;
	}
	if (end != t->last + 1)
		FOREIGN("'%s' ends at block %llu, not %llu", ours[2], U(end - 1), U(t->last));
	return T_OURS;
}

static void mbr_make(const struct unit *u, uint8_t b[BLOCK])
{
	static const uint8_t e[8] = {0, 0, 2, 0, 0xee, 0xff, 0xff, 0xff};

	memset(b, 0, BLOCK);
	memcpy(b + 446, e, 8);
	put32(b + 454, 1);
	put32(b + 458, u->blocks - 1 > 0xffffffff ? 0xffffffff : (uint32_t)(u->blocks - 1));
	b[510] = 0x55;
	b[511] = 0xaa;
}

/* The kernel does not look for a table behind any other first block (block/partitions/efi.c) */
static bool mbr_ok(const struct unit *u)
{
	uint8_t b[BLOCK];
	bool found = false;

	unit_read(u, 0, b, 1);
	for (int i = 0; i < 4; i++)
		found |= b[446 + 16 * i + 4] == 0xee && le32(b + 446 + 16 * i + 8) == 1;
	return found && b[510] == 0x55 && b[511] == 0xaa;
}

void tables_read(const struct unit *u, struct tables *ts)
{
	memset(ts, 0, sizeof(*ts));
	copy_read(u, 0, &ts->c[0]);
	copy_read(u, 1, &ts->c[1]);
	ts->mbr_ok = mbr_ok(u);
	ts->use = !ts->c[0].bad[0] ? &ts->c[0] : !ts->c[1].bad[0] ? &ts->c[1] : NULL;
	ts->same = ts->mbr_ok && !ts->c[0].bad[0] && !ts->c[1].bad[0] && same_table(&ts->c[0].t, &ts->c[1].t);
	ts->kind = T_FOREIGN;
	if (!ts->use)
		snprintf(ts->why, sizeof(ts->why), "neither copy can be used");
	else if (ts->c[0].header_ok && ts->c[0].array != 2)
		snprintf(ts->why, sizeof(ts->why), "the entries are at block %llu, not 2", U(ts->c[0].array));
	else
		ts->kind = kind_of(&ts->use->t, ts->why);
}

void tables_expect(const struct unit *u, struct tables *ts)
{
	tables_read(u, ts);
	if (ts->kind == T_FOREIGN)
		die("the partition table is not as expected: %s", ts->why);
	if (!ts->same)
		die("the two copies of the partition table differ or one is damaged: repair it first");
}

/* What a plan was made for, and what the PC has in its backup */
void table_id(const struct table *t, char out[65])
{
	struct sha256 s;
	uint8_t n[16];

	sha256_init(&s);
	put64(n, t->first);
	put64(n + 8, t->last);
	sha256_add(&s, t->guid, 16);
	sha256_add(&s, n, 16);
	sha256_add(&s, t->raw, t->n * ENTRY);
	sha256_hex(&s, out);
}

/* ---- plans ---- */
void table_stock(const struct table *now, struct table *new)
{
	*new = *now;
	memset(new->raw + N_STOCK * ENTRY, 0, (N_ALL - N_STOCK) * ENTRY);
	put64(new->raw + P_USERDATA * ENTRY + 40, new->last);
	entries_parse(new);
}

/* Where the state partition would start in a stock table, or 0 if Android would keep too little */
static uint64_t state_start(const struct table *t, const char *state)
{
	uint64_t room = t->last + 1 - t->p[P_USERDATA].start, fixed = 2 * SYSTEM + ANDROID_MIN + ALIGN, n;

	if (!strcmp(state, "max"))
		n = room > fixed ? room - fixed : 0;
	else if (!strcmp(state, "10") || !strcmp(state, "40") || !strcmp(state, "90"))
		n = strtoull(state, NULL, 10) * GIB / BLOCK;
	else
		die("the size is 10, 40, 90 or max, not '%s'", state);
	if (n < 10 * GIB / BLOCK || room < n + fixed)
		return 0;
	return (t->last + 1 - n) / ALIGN * ALIGN;
}

bool table_fits(const struct table *now, const char *state, uint64_t *android)
{
	struct table *t = xmalloc(sizeof(*t));
	uint64_t s;

	table_stock(now, t);
	s = state_start(t, state);
	*android = s ? s - 2 * SYSTEM - t->p[P_USERDATA].start : 0;
	free(t);
	return s != 0;
}

static void entry_make(struct table *t, uint32_t i, uint64_t start, uint64_t end)
{
	uint8_t *e = t->raw + i * ENTRY;
	const char *name = ours[i - N_STOCK];

	memset(e, 0, ENTRY);
	memcpy(e, i == P_STATE ? type_luks : type_linux, 16);
	if (getrandom(e + 16, 16, 0) != 16)
		die("no random numbers: %s", strerror(errno));
	e[16 + 7] = (e[16 + 7] & 0x0f) | 0x40;
	e[16 + 8] = (e[16 + 8] & 0x3f) | 0x80;
	put64(e + 32, start);
	put64(e + 40, end);
	for (int k = 0; name[k]; k++)
		e[56 + 2 * k] = (uint8_t)name[k];
}

void table_plan(const struct table *now, const char *state, struct table *new)
{
	uint64_t s;
	char why[128];

	table_stock(now, new);
	s = state_start(new, state);
	if (!s)
		die("%s%s does not fit: Android keeps at least %llu GiB, the systems need 2 and the state 10", state,
		    strcmp(state, "max") ? " GiB" : "", U(ANDROID_MIN * BLOCK / GIB));
	put64(new->raw + P_USERDATA * ENTRY + 40, s - 2 * SYSTEM - 1);
	entry_make(new, P_SYS1, s - 2 * SYSTEM, s - SYSTEM - 1);
	entry_make(new, P_SYS2, s - SYSTEM, s - 1);
	entry_make(new, P_STATE, s, new->last);
	entries_parse(new);
	if (kind_of(new, why) != T_OURS)
		die("the plan is wrong: %s", why);
}

/* ---- writes ---- */
static void copy_write(const struct unit *u, int second, const struct copy *old, const struct table *t)
{
	uint64_t at = second ? u->blocks - 1 : 1, n = (t->n * ENTRY + BLOCK - 1) / BLOCK;
	/* a second copy whose header is lost: right behind the last usable block, its place by the specification */
	uint64_t array = second ? old->header_ok ? old->array : t->last + 1 : 2;
	uint8_t *h = xmalloc((n + 1) * BLOCK), *e = h + BLOCK;
	struct copy *now = xmalloc(sizeof(*now));

	unit_read(u, array, e, n);
	memcpy(e, t->raw, t->n * ENTRY);
	memset(h, 0, BLOCK);
	memcpy(h, "EFI PART", 8);
	put32(h + 8, 0x10000);
	put32(h + 12, 92);
	put64(h + 24, at);
	put64(h + 32, second ? 1 : u->blocks - 1);
	put64(h + 40, t->first);
	put64(h + 48, t->last);
	memcpy(h + 56, t->guid, 16);
	put64(h + 72, array);
	put32(h + 80, t->n);
	put32(h + 84, ENTRY);
	put32(h + 88, crc32_of(t->raw, t->n * ENTRY));
	put32(h + 16, crc32_of(h, 92));
	if (second) {
		unit_write(u, array, e, n);
		unit_flush(u);
		unit_write(u, at, h, 1);
	} else {
		unit_write(u, at, h, n + 1);	/* in one write: Android finds no partitions while this copy is damaged */
	}
	unit_flush(u);
	copy_read(u, second, now);
	if (now->bad[0] || !same_table(&now->t, t))
		die("the %s copy of the partition table reads back wrong (%s): repair it", second ? "second" : "first",
		    now->bad[0] ? now->bad : "other content");
	free(now);
	free(h);
}

void table_write(const struct unit *u, const struct table *t)
{
	struct tables *ts = xmalloc(sizeof(*ts));

	tables_read(u, ts);
	/* A copy that is right stays. The second goes first, and none goes while the other cannot be used */
	for (int i = 1; i >= 0; i--) {
		if (!ts->c[i].bad[0] && same_table(&ts->c[i].t, t))
			continue;
		if (ts->c[!i].bad[0])
			die("the other copy of the partition table cannot be used (%s)", ts->c[!i].bad);
		copy_write(u, i, &ts->c[i], t);
		tables_read(u, ts);
	}
	if (!ts->mbr_ok) {
		uint8_t b[BLOCK];

		mbr_make(u, b);
		unit_write(u, 0, b, 1);
		unit_flush(u);
	}
	tables_read(u, ts);
	if (!ts->same || !same_table(&ts->use->t, t))
		die("the partition table reads back wrong: repair it");
	free(ts);
}

void table_repair(const struct unit *u)
{
	struct tables *ts = xmalloc(sizeof(*ts));

	tables_read(u, ts);
	if (!ts->use)
		die("neither copy of the partition table can be used: put back the one from the backup");
	if (ts->kind == T_FOREIGN)
		die("the partition table is not as expected: %s", ts->why);
	if (ts->same) {
		say("nothing to repair");
	} else {
		struct table *t = xmalloc(sizeof(*t));

		*t = ts->use->t;
		table_write(u, t);
		say("repaired from the %s copy", ts->use == &ts->c[0] ? "first" : "second");
		free(t);
	}
	free(ts);
}

static bool sum_is(const void *p, size_t n, const char *want)
{
	struct sha256 s;
	char got[65];

	sha256_init(&s);
	sha256_add(&s, p, n);
	sha256_hex(&s, got);
	return !strcmp(got, want);
}

/* stdin: the backup's regions "head" and "tail", the unit's blocks before the first usable one and after the last */
void table_restore(const struct unit *u, const char *list, const char *headset)
{
	struct listed head, tail;
	char got[65];
	const size_t most = 256 * BLOCK;
	struct tables *ts = xmalloc(sizeof(*ts));
	uint8_t *b = xmalloc(most);
	struct unit saved = {.no = u->no, .fd = -1, .blocks = u->blocks};
	uint64_t last;
	size_t n;

	tables_read(u, ts);
	if (ts->use)
		die("the partition table can still be read, and an old one would bring old marks back: use repair");
	list_find(list, headset, "head", &head);
	list_find(list, headset, "tail", &tail);
	n = in_read(b, most);
	if (n % BLOCK || n < 6 * BLOCK || n == most)
		die("%zu bytes are no saved table", n);
	if (head.blocks != u->blocks || head.start || head.count >= n / BLOCK || tail.count != n / BLOCK - head.count ||
	    !sum_is(b, head.count * BLOCK, head.sha) || !sum_is(b + head.count * BLOCK, tail.count * BLOCK, tail.sha))
		die("the data is not the table of this backup");
	saved.head = b;
	saved.n_head = le64(b + BLOCK + 40);
	last = le64(b + BLOCK + 48);
	if (last >= u->blocks || saved.n_head >= n / BLOCK || saved.n_head + (u->blocks - 1 - last) != n / BLOCK)
		die("the saved table is damaged or was made for a unit of another size");
	saved.tail = b + saved.n_head * BLOCK;
	saved.n_tail = u->blocks - 1 - last;
	if (saved.n_head != head.count)
		die("the saved table is damaged");
	tables_read(&saved, ts);
	if (ts->kind == T_FOREIGN || !ts->same)
		die("the saved table is not as expected: %s", ts->why[0] ? ts->why : "its copies differ");
	unit_write(u, last + 1, saved.tail, saved.n_tail);
	unit_flush(u);
	unit_sum(u, last + 1, saved.n_tail * BLOCK, got);
	if (strcmp(got, tail.sha))
		die("the second copy reads back wrong: run this again, or repair it");
	unit_write(u, 0, saved.head, saved.n_head);
	unit_flush(u);
	unit_sum(u, 0, saved.n_head * BLOCK, got);
	tables_read(u, ts);
	if (!ts->same || strcmp(got, head.sha))
		die("the partition table reads back wrong: repair it");
	say("the saved table is back, with the slot marks of its time");
	free(ts);
	free(b);
}
