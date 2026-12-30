// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The backup's list, its regions, and putting single partitions back.
 *
 * Every block of every unit is in the list exactly once: the blocks before the first usable one ("head"), partitions
 * ("p02-persist"), the space between them ("gap1" ...), the blocks after the last usable one ("tail"). userdata and
 * our own partitions are listed as "skip": they are not copied. A unit without a table that can be used is one region,
 * "whole"; the unit with userdata must have one. The list:
 *
 *   oqvr-backup 1
 *   headset ID
 *   made YYYY-MM-DD                          (added on the PC, for people: the headset cannot check it, and ignores it)
 *   unit NUMBER blocks COUNT table ID|none
 *   region UNIT NAME START COUNT [SHA256]     (the sums are added on the PC, tools/headset-backup.py)
 *   skip UNIT NAME START COUNT
 *   end
 */
#define _GNU_SOURCE
#include "store.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_REGIONS	(2 * MAX_ENTRIES + 3)
#define IN_MEMORY	(256ull * MIB)

struct region {
	char name[48];
	uint64_t start, count;
	bool skip;
};

static int by_start(const void *a, const void *b)
{
	const struct region *x = a, *y = b;

	return x->start < y->start ? -1 : x->start > y->start;
}

static int regions(const struct unit *u, struct region *r, char id[65])
{
	struct tables *ts = xmalloc(sizeof(*ts));
	struct region *p = xmalloc(MAX_ENTRIES * sizeof(*p));
	const struct table *t;
	uint64_t at;
	int n = 0, np = 0, gaps = 0;

	tables_read(u, ts);
	if (u->no == 0 && ts->kind == T_FOREIGN)
		die("the partition table of unit 0 is not as expected: %s", ts->why);
	if (!ts->use) {
		r[0] = (struct region){"whole", 0, u->blocks, false};
		strcpy(id, "none");
		free(ts);
		free(p);
		return 1;
	}
	t = &ts->use->t;
	table_id(t, id);
	for (uint32_t i = 0; i < t->n; i++) {
		if (!t->p[i].count)
			continue;
		/* the name becomes a file's name on the PC */
		snprintf(p[np].name, sizeof(p[np].name), "p%02u-%s", i + 1, t->p[i].name);
		for (char *c = p[np].name; *c; c++)
			if (!(*c >= '0' && *c <= '9') && !(*c >= 'a' && *c <= 'z') && !(*c >= 'A' && *c <= 'Z') && *c != '_')
				*c = '-';
		p[np].start = t->p[i].start;
		p[np].count = t->p[i].count;
		p[np].skip = !strcmp(t->p[i].name, "userdata") || part_is_ours(t->p[i].name);
		np++;
	}
	qsort(p, (size_t)np, sizeof(*p), by_start);
	r[n++] = (struct region){"head", 0, t->first, false};
	at = t->first;
	for (int i = 0; i <= np; i++) {
		uint64_t next = i < np ? p[i].start : t->last + 1;

		if (next > at) {
			r[n] = (struct region){"", at, next - at, false};
			snprintf(r[n++].name, sizeof(r[0].name), "gap%d", ++gaps);
		}
		if (i < np) {
			r[n++] = p[i];
			at = p[i].start + p[i].count;
		}
	}
	r[n++] = (struct region){"tail", t->last + 1, u->blocks - 1 - t->last, false};
	free(ts);
	free(p);
	return n;
}

void backup_list(const struct unit *u, int n, const char *headset)
{
	struct region *r = xmalloc(MAX_REGIONS * sizeof(*r));
	char id[65];

	if (u[0].no != 0)
		die("the backup needs unit 0");
	say("oqvr-backup 1");
	say("headset %s", headset);
	for (int i = 0; i < n; i++) {
		int k = regions(&u[i], r, id);

		say("unit %d blocks %llu table %s", u[i].no, U(u[i].blocks), id);
		for (int m = 0; m < k; m++)
			say("%s %d %s %llu %llu", r[m].skip ? "skip" : "region", u[i].no, r[m].name, U(r[m].start), U(r[m].count));
	}
	say("end");
	free(r);
}

/* name: UNIT/REGION. The bytes go to stdout, their sum to stderr: the PC compares it with what it stored */
void backup_read(const struct unit *u, int n, const char *name)
{
	struct region *r = xmalloc(MAX_REGIONS * sizeof(*r));
	uint8_t *b = xmalloc(MIB);
	char *slash, id[65];
	long no = strtol(name, &slash, 10);

	for (int i = 0; i < n; i++) {
		int k = u[i].no == no && *slash == '/' ? regions(&u[i], r, id) : 0;

		for (int m = 0; m < k; m++) {
			struct sha256 s;

			if (strcmp(r[m].name, slash + 1))
				continue;
			if (r[m].skip)
				die("%s is not part of a backup", name);
			sha256_init(&s);
			for (uint64_t at = 0, c; at < r[m].count; at += c) {
				c = r[m].count - at < MIB / BLOCK ? r[m].count - at : MIB / BLOCK;
				unit_read(&u[i], r[m].start + at, b, c);
				sha256_add(&s, b, c * BLOCK);
				out_write(b, c * BLOCK);
			}
			sha256_hex(&s, id);
			fprintf(stderr, "sha256 %s\n", id);
			free(b);
			free(r);
			return;
		}
	}
	die("no region %s", name);
}

/*
 * One region of unit 0 in the list of a complete backup of this headset. Everything that is put back from a backup goes
 * through here: another headset's table or persist would fit, and be wrong.
 */
void list_find(const char *list, const char *headset, const char *name, struct listed *in)
{
	char line[512], who[128] = "", rn[48], sha[65];
	unsigned long long c0, c1;
	bool first = true, whole = false;
	int no;
	FILE *f = fopen(list, "re");

	memset(in, 0, sizeof(*in));
	if (!f)
		die("%s: %s", list, strerror(errno));
	while (fgets(line, sizeof(line), f)) {
		if (first && strcmp(line, "oqvr-backup 1\n"))
			die("%s is no list of a backup", list);
		first = false;
		sscanf(line, "headset %127s", who);
		if (sscanf(line, "unit %d blocks %llu", &no, &c0) == 2 && no == 0)
			in->blocks = c0;
		if (sscanf(line, "region %d %47s %llu %llu %64s", &no, rn, &c0, &c1, sha) == 5 && no == 0 && !strcmp(rn, name)) {
			in->start = c0;
			in->count = c1;
			strcpy(in->sha, sha);
		}
		whole |= !strcmp(line, "end\n");
	}
	fclose(f);
	if (strcmp(who, headset))
		die("this is the backup of another headset (%s, not %s)", who, headset);
	if (!whole || !in->count)
		die("the list is incomplete, or has no %s with its sum", name);
}

/*
 * What may be put back from here. persist cannot be had anywhere else; super and the two xros are only large. The
 * others of unit 0 hold requests, keys and lock state that go with the present state of Android and the chip: an old
 * copy could lock Android out. The other units hold the bootloader and what fastboot can write.
 */
static const char *const back[] = {"p02-persist", "p05-xros_a", "p06-super", "p07-xros_b"};

/* stdin: the region's bytes. check: everything but the writes */
void backup_restore(const struct unit *u, const char *list, const char *headset, const char *name, bool check)
{
	char got[65], id[65], extra;
	struct listed in;
	struct tables *ts = xmalloc(sizeof(*ts));
	struct region *r = xmalloc(MAX_REGIONS * sizeof(*r));
	bool allowed = false, found = false;
	uint8_t *b;
	struct sha256 s;
	uint64_t step, count;
	int k;

	if (name[0] != '0' || name[1] != '/')
		die("%s: only partitions of unit 0 are put back from here", name);
	name += 2;
	for (size_t i = 0; i < sizeof(back) / sizeof(back[0]); i++)
		allowed |= !strcmp(name, back[i]);
	if (!allowed)
		die("%s is not put back: an old copy would not fit the present state", name);
	list_find(list, headset, name, &in);
	tables_expect(u, ts);
	k = regions(u, r, id);
	for (found = false; k-- && !found;)
		found = !strcmp(r[k].name, name) && r[k].start == in.start && r[k].count == in.count && u->blocks == in.blocks;
	if (!found)
		die("%s has another place or size than in the backup", name);

	/* What fits into memory is checked before the first write. A larger one is checked while it is written */
	count = in.count;
	step = count * BLOCK <= IN_MEMORY ? count : IN_MEMORY / BLOCK;
	b = xmalloc(step * BLOCK);
	sha256_init(&s);
	for (uint64_t at = 0, c; at < count; at += c) {
		c = count - at < step ? count - at : step;
		if (in_read(b, c * BLOCK) != c * BLOCK)
			die("%s is incomplete: put it back again", name);
		sha256_add(&s, b, c * BLOCK);
		if (at + c == count) {
			sha256_hex(&s, got);
			if (strcmp(got, in.sha) || in_read(&extra, 1))
				die("the data is not that of the backup: %s", name);
		}
		for (uint64_t w = 0, m; !check && w < c; w += m) {
			m = c - w < MIB / BLOCK ? c - w : MIB / BLOCK;
			unit_write(u, in.start + at + w, b + w * BLOCK, m);
		}
	}
	if (!check) {
		unit_flush(u);
		unit_sum(u, in.start, count * BLOCK, got);
		if (strcmp(got, in.sha))
			die("%s reads back other than written: put it back again", name);
	}
	say("%s %s", name, check ? "can be put back" : "is back");
	free(b);
	free(r);
	free(ts);
}
