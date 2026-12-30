/* SPDX-License-Identifier: GPL-3.0-or-later */
/* oqvr-store: what its files share. The program is described in main.c. */
#ifndef OQVR_STORE_H
#define OQVR_STORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sha256.h"

#define BLOCK	4096u			/* the storage's logical block */
#define MIB	(1u << 20)
#define GIB	(1ull << 30)
#define HEAD	MIB			/* a system partition before its first part: header, manifest, notes */
#define U(x)	((unsigned long long)(x))

/* ---- io.c: storage units, sums, the end of the program ---- */
struct unit {
	int no, fd;
	uint64_t blocks;
	const uint8_t *head, *tail;	/* fd < 0: a saved table in memory, the unit's first and last blocks */
	uint64_t n_head, n_tail;
};

/* Ends the program: 1 as long as nothing was written, 2 from the first write on */
void die(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void *xmalloc(size_t n);

void std_open(void);
void unit_open(struct unit *u, int no, const char *path, bool write);
void unit_read(const struct unit *u, uint64_t block, void *buf, uint64_t count);
void unit_write(const struct unit *u, uint64_t block, const void *buf, uint64_t count);
void unit_flush(const struct unit *u);	/* to the storage, and out of the page cache, so that a read is a real one */
void unit_zero(const struct unit *u, uint64_t block, uint64_t count);	/* written, flushed, read back */
void unit_sum(const struct unit *u, uint64_t block, uint64_t bytes, char out[65]);
size_t in_read(void *buf, size_t n);	/* stdin, until n bytes or its end */
void out_write(const void *buf, size_t n);

uint32_t crc32_of(const void *p, size_t n);
bool all_zero(const void *p, size_t n);
uint32_t le32(const uint8_t *p);
uint64_t le64(const uint8_t *p);
void put32(uint8_t *p, uint32_t v);
void put64(uint8_t *p, uint64_t v);

/* ---- gpt.c: the partition table ---- */
#define ENTRY		128u
#define MAX_ENTRIES	128u

struct part {
	char name[37];
	uint64_t start, count;		/* count 0: the entry is empty */
};

struct table {
	uint64_t first, last;		/* usable blocks */
	uint32_t n;
	uint8_t guid[16];
	uint8_t raw[MAX_ENTRIES * ENTRY];
	struct part p[MAX_ENTRIES];
};

/* One of the two copies. bad: why it cannot be used, or empty */
struct copy {
	char bad[96];
	bool header_ok;			/* then array is right even when the entries are not */
	uint64_t array;			/* the entries' first block */
	uint8_t header[BLOCK];
	struct table t;
};

enum kind { T_STOCK, T_OURS, T_FOREIGN };

struct tables {
	struct copy c[2];		/* the first at the unit's start, the second at its end */
	bool mbr_ok;
	const struct copy *use;		/* the first if it can be used, else the second, else NULL */
	bool same;			/* both can be used and say the same, and the first block is right */
	enum kind kind;			/* of the one in use */
	char why[128];			/* T_FOREIGN: what is not as expected */
};

enum { P_PERSIST = 1, P_MISC = 2, P_METADATA = 7, P_USERDATA = 8, P_SYS1 = 9, P_SYS2 = 10, P_STATE = 11 };

void tables_read(const struct unit *u, struct tables *ts);
void tables_expect(const struct unit *u, struct tables *ts);	/* both the same, and stock or ours; else dies */
bool part_is_ours(const char *name);
void table_id(const struct table *t, char out[65]);
void table_plan(const struct table *now, const char *state, struct table *new);
void table_stock(const struct table *now, struct table *new);
bool table_fits(const struct table *now, const char *state, uint64_t *android);
void table_write(const struct unit *u, const struct table *t);
void table_repair(const struct unit *u);
void table_restore(const struct unit *u, const char *list, const char *headset);

/* ---- image.c: signed systems in the two system partitions ---- */
#define MAX_PARTS 256
struct image {
	char version[32], release[17], id[65];	/* id: the manifest's sha256 */
	uint32_t manifest;			/* its length */
	uint64_t size;
	int n;
	struct {
		char name[128], role[16], sha[65];
		uint64_t off, len;
	} p[MAX_PARTS];
};

struct slot {
	bool valid, tried, good;	/* valid: signature and manifest; the parts are read by slot_sums */
	uint32_t seq;			/* the higher one was written later */
	char bad[128];
	struct part at;
	struct image im;
};

void key_read(const char *path);
void slots_read(const struct unit *u, const struct table *t, struct slot s[2]);
bool slot_sums(const struct unit *u, struct slot *s);
void slot_write(const struct unit *u, const struct table *t, int running);
int slot_pick(const struct unit *u, struct slot s[2], bool other);	/* 0, 1, or -1: start Android */
void slot_mark(const struct unit *u, struct slot *s, bool good);

/* ---- backup.c ---- */
struct listed {				/* a region of unit 0 in a backup's list */
	uint64_t blocks, start, count;	/* blocks: the whole unit's */
	char sha[65];
};

void list_find(const char *list, const char *headset, const char *name, struct listed *in);
void backup_list(const struct unit *u, int n, const char *headset);
void backup_read(const struct unit *u, int n, const char *name);
void backup_restore(const struct unit *u, const char *list, const char *headset, const char *name, bool check);
#endif
