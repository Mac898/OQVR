// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-store: the storage of a headset with an unlocked bootloader: its backup, Linux's partitions, the systems in
 * them, and the way back to stock. One static program for an initramfs. IT WORKS ON IMAGE FILES ONLY and refuses block
 * devices (io.c, unit_open).
 *
 * Reading:
 *   list --unit N=FILE ... --headset ID           what a backup consists of (backup.c)
 *   read --unit N=FILE ... UNIT/REGION            one region to stdout, "sha256 SUM" to stderr
 *   table --unit 0=FILE                           state of the partition table, its ID, its partitions
 *   plan --unit 0=FILE                            which sizes of the state partition fit
 *   plan --unit 0=FILE --state 10|40|90|max       the partitions there would be
 *   systems --unit 0=FILE --pub KEY               the two systems: version, tried, good
 *   pick --unit 0=FILE --pub KEY [--other]        the system to start, all its sums checked, and its parts; exit 3:
 *                                                 none, start Android. --other: the one that would not be started
 * Writing; nothing is written unless every check before it passed:
 *   make-room --unit 0=FILE --state SIZE --table ID     Linux's partitions; ends all data in Android and Linux
 *   stock --unit 0=FILE --table ID                      the partitions as they were; ends all data in Linux
 *   repair --unit 0=FILE                                a table that was cut off: the damaged copy from the other
 *   restore-table --unit 0=FILE --headset ID --list LIST < head+tail    a table of which no copy can be read, from
 *                                                       the backup of this headset
 *   restore --unit 0=FILE --headset ID --list LIST [--check] 0/REGION < data      one partition, from the backup
 *   write-system --unit 0=FILE --pub KEY [--running 1|2] < IMAGE    to the partition not in use
 *   mark --unit 0=FILE --pub KEY 1|2 tried|good
 *
 * --table ID is the ID that `table` printed when the user was shown the plan, so that nothing else is changed.
 * Exit: 0 done; 1 refused, nothing written; 2 stopped after a write began (README.md says what is left then); 3 pick.
 */
#define _GNU_SOURCE
#include "store.h"
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_UNITS	8
#define BLANK		(16u * MIB / BLOCK)	/* enough of userdata and of a LUKS2 header (both copies, all key slots) */

static void parts_say(const struct table *t)
{
	for (uint32_t i = 0; i < t->n; i++)
		if (t->p[i].count)
			say("part %u %s %llu %llu", i + 1, t->p[i].name, U(t->p[i].start), U(t->p[i].count));
}

static void cmd_table(const struct unit *u)
{
	struct tables *ts = xmalloc(sizeof(*ts));
	char id[65];

	tables_read(u, ts);
	if (ts->kind == T_FOREIGN)
		say("state %s: %s", ts->use ? "foreign" : "unreadable", ts->why);
	else
		say("state %s", !ts->same ? "repair" : ts->kind == T_OURS ? "installed" : "stock");
	for (int i = 0; i < 2; i++)
		say("copy %d %s", i + 1, ts->c[i].bad[0] ? ts->c[i].bad : "ok");
	if (!ts->mbr_ok)
		say("first block damaged");
	if (ts->use) {
		table_id(&ts->use->t, id);
		say("table %s", id);
		parts_say(&ts->use->t);
	}
	free(ts);
}

static void cmd_plan(const struct unit *u, const char *state)
{
	static const char *const sizes[] = {"10", "40", "90", "max"};
	struct tables *ts = xmalloc(sizeof(*ts));
	struct table *new = xmalloc(sizeof(*new));
	uint64_t android;
	char id[65];

	tables_expect(u, ts);
	table_id(&ts->use->t, id);
	say("table %s", id);
	for (int i = 0; !state && i < 4; i++) {
		if (table_fits(&ts->use->t, sizes[i], &android))
			say("size %s android %llu MiB", sizes[i], U(android * BLOCK / MIB));
		else
			say("size %s does not fit", sizes[i]);
	}
	if (state) {
		table_plan(&ts->use->t, state, new);
		parts_say(new);
	}
	free(new);
	free(ts);
}

/*
 * A Quest OS update that is not finished keeps parts of Android in userdata. Dividing the storage would destroy them,
 * and no Android would start. Source of the layout: AOSP bootable/recovery, bootloader_message.h
 * (misc_virtual_ab_message); states 2 and 3 are "snapshotted" and "merging".
 */
static void update_pending(const struct unit *u, const struct table *t)
{
	uint8_t b[BLOCK];

	if (t->p[P_MISC].count < 16)
		die("misc is too small");
	unit_read(u, t->p[P_MISC].start + (32u << 10) / BLOCK, b, 1);
	if (le32(b + 1) == 0x56740ab0 && (b[5] == 2 || b[5] == 3))
		die("a Quest OS update is not finished: start Android and let it finish first");
}

static void expect_id(const struct table *t, const char *want)
{
	char id[65];

	table_id(t, id);
	if (!want || strcmp(id, want))
		die("the partition table is another one than the plan was made for (%.12s, not %.12s)", id, want ? want : "none");
}

static void blank(const struct unit *u, const struct part *p, uint64_t most)
{
	if (p->count)
		unit_zero(u, p->start, p->count < most ? p->count : most);
}

/* The state first: with its LUKS header gone, its data is */
static void blank_ours(const struct unit *u, const struct table *t)
{
	blank(u, &t->p[P_STATE], BLANK);
	blank(u, &t->p[P_SYS1], HEAD / BLOCK);
	blank(u, &t->p[P_SYS2], HEAD / BLOCK);
}

/*
 * The table is the last write. Up to there Android finds its partitions as they were, empty, and sets them up anew;
 * after it, the same at the new size. The other way round, a cut would leave a file system larger than its partition.
 */
static void cmd_make_room(const struct unit *u, const char *state, const char *id)
{
	struct tables *ts = xmalloc(sizeof(*ts));
	struct table *new = xmalloc(sizeof(*new)), *now;

	if (!state)
		die("--state is missing");
	tables_expect(u, ts);
	now = &ts->c[0].t;
	expect_id(now, id);
	update_pending(u, now);
	table_plan(now, state, new);
	blank(u, &now->p[P_USERDATA], BLANK);
	blank(u, &now->p[P_METADATA], now->p[P_METADATA].count);
	blank_ours(u, now);
	blank_ours(u, new);	/* what an earlier installation or Android left at these places */
	table_write(u, new);
	say("the storage is divided");
	parts_say(new);
	free(new);
	free(ts);
}

/* Android's data stays: its file system does not mind a partition that grew */
static void cmd_stock(const struct unit *u, const char *id)
{
	struct tables *ts = xmalloc(sizeof(*ts));
	struct table *new = xmalloc(sizeof(*new)), *now;

	tables_expect(u, ts);
	now = &ts->c[0].t;
	if (ts->kind == T_STOCK) {
		say("the partitions are Android's already");
	} else {
		expect_id(now, id);
		table_stock(now, new);
		blank_ours(u, now);
		table_write(u, new);
		say("the partitions are Android's again");
	}
	free(new);
	free(ts);
}

static void slot_say(const struct slot *s, int i)
{
	if (s->valid)
		say("system %d version %s release %s number %u %s", i + 1, s->im.version, s->im.release, s->seq,
		    s->good ? "good" : s->tried ? "tried" : "new");
	else
		say("system %d none: %s", i + 1, s->bad);
}

static int cmd_pick(const struct unit *u, struct slot s[2], bool other)
{
	int i = slot_pick(u, s, other);

	if (i < 0)
		return 3;
	slot_say(&s[i], i);
	/* name, first block in the unit, bytes: what a starter needs to load them */
	for (int k = 0; k < s[i].im.n; k++)
		say("part %s %s %llu %llu %s", s[i].im.p[k].role, s[i].im.p[k].name,
		    U(s[i].at.start + s[i].im.p[k].off / BLOCK), U(s[i].im.p[k].len), s[i].im.p[k].sha);
	return 0;
}

static int number_1_2(const char *s)
{
	if (strcmp(s, "1") && strcmp(s, "2"))
		die("the system is 1 or 2, not '%s'", s);
	return *s - '1';
}

int main(int argc, char **argv)
{
	static const struct option opts[] = {
		{"unit", 1, 0, 'u'}, {"headset", 1, 0, 'h'}, {"state", 1, 0, 's'}, {"table", 1, 0, 't'}, {"pub", 1, 0, 'p'},
		{"running", 1, 0, 'r'}, {"list", 1, 0, 'l'}, {"other", 0, 0, 'o'}, {"check", 0, 0, 'c'}, {0},
	};
	static const char *const writes[] = {"make-room", "stock", "repair", "restore-table", "restore", "write-system", "mark"};
	const char *cmd = argc > 1 ? argv[1] : "", *headset = NULL, *state = NULL, *id = NULL, *pub = NULL, *list = NULL;
	const char *path[MAX_UNITS] = {0};
	struct unit u[MAX_UNITS];
	bool other = false, check = false, w = false;
	int c, n = 0, running = -1, left;
	struct tables *ts;
	struct slot *s;

	std_open();
	setvbuf(stdout, NULL, _IOFBF, 1 << 16);
	while (argc > 1 && (c = getopt_long(argc - 1, argv + 1, "", opts, NULL)) != -1) {
		switch (c) {
		case 'u':
			if (optarg[0] < '0' || optarg[0] >= '0' + MAX_UNITS || optarg[1] != '=' || path[optarg[0] - '0'])
				die("--unit is NUMBER=FILE, each number once, not '%s'", optarg);
			path[optarg[0] - '0'] = optarg + 2;
			break;
		case 'h': headset = optarg; break;
		case 's': state = optarg; break;
		case 't': id = optarg; break;
		case 'p': pub = optarg; break;
		case 'l': list = optarg; break;
		case 'r': running = number_1_2(optarg); break;
		case 'o': other = true; break;
		case 'c': check = true; break;
		default: die("usage: see the head of main.c");
		}
	}
	argv += optind + 1;
	left = argc - 1 - optind;
	if (left < 0)
		die("usage: see the head of main.c");
	for (size_t i = 0; i < sizeof(writes) / sizeof(writes[0]); i++)
		w |= !strcmp(cmd, writes[i]);
	for (int i = 0; i < MAX_UNITS; i++)
		if (path[i])
			unit_open(&u[n++], i, path[i], w && !check);
	if (headset && (!*headset || strlen(headset) > 63 || headset[strcspn(headset, " \t\r\n")]))
		die("--headset is one word of at most 63 characters");
	if (!n || u[0].no != 0)
		die("--unit 0=FILE is missing");

	if (!strcmp(cmd, "list") && headset && !left) {
		backup_list(u, n, headset);
	} else if (!strcmp(cmd, "read") && left == 1) {
		backup_read(u, n, argv[0]);
	} else if (n > 1) {
		die("%s takes unit 0 only", cmd);
	} else if (!strcmp(cmd, "table") && !left) {
		cmd_table(u);
	} else if (!strcmp(cmd, "plan") && !left) {
		cmd_plan(u, state);
	} else if (!strcmp(cmd, "make-room") && !left) {
		cmd_make_room(u, state, id);
	} else if (!strcmp(cmd, "stock") && !left) {
		cmd_stock(u, id);
	} else if (!strcmp(cmd, "repair") && !left) {
		table_repair(u);
	} else if (!strcmp(cmd, "restore-table") && !left && headset && list) {
		table_restore(u, list, headset);
	} else if (!strcmp(cmd, "restore") && left == 1 && headset && list) {
		backup_restore(u, list, headset, argv[0], check);
	} else if (pub && (!strcmp(cmd, "systems") || !strcmp(cmd, "pick") || !strcmp(cmd, "write-system") || !strcmp(cmd, "mark"))) {
		ts = xmalloc(sizeof(*ts));
		s = xmalloc(2 * sizeof(*s));
		key_read(pub);
		tables_read(u, ts);
		/* one damaged copy of the table does not keep a system from being started or marked */
		if (ts->kind == T_FOREIGN || !strcmp(cmd, "write-system"))
			tables_expect(u, ts);
		slots_read(u, &ts->use->t, s);
		if (!strcmp(cmd, "pick") && !left) {
			c = cmd_pick(u, s, other);
			fflush(stdout);
			return c;
		} else if (!strcmp(cmd, "write-system") && !left) {
			slot_write(u, &ts->use->t, running);
		} else if (!strcmp(cmd, "mark") && left == 2 && (!strcmp(argv[1], "tried") || !strcmp(argv[1], "good"))) {
			slot_mark(u, &s[number_1_2(argv[0])], !strcmp(argv[1], "good"));
		} else if (!strcmp(cmd, "systems") && !left) {
			slot_say(&s[0], 0);
			slot_say(&s[1], 1);
		} else {
			die("usage: see the head of main.c");
		}
		free(s);
		free(ts);
	} else {
		die("usage: see the head of main.c");
	}
	if (fflush(stdout))
		die("the output cannot be written");
	return 0;
}
