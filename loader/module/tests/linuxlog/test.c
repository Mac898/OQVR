// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host test of linux_log.h: the zone table against the device tree's layout
 * and Android's ramoops zones, the header checks, and the ring read back after
 * writes made the way pstore's persistent_ram_write() makes them.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "linux_log.h"

static int fails, checks;

static void check(int ok, const char *what)
{
	checks++;
	if (!ok) {
		fails++;
		printf("FAIL %s\n", what);
	}
}

static void put32(unsigned char *p, unsigned int v)
{
	p[0] = v;
	p[1] = v >> 8;
	p[2] = v >> 16;
	p[3] = v >> 24;
}

static void header(unsigned char *zone, unsigned int sig, unsigned int start, unsigned int used)
{
	put32(zone, sig);
	put32(zone + 4, start);
	put32(zone + 8, used);
}

/* pstore's ring (fs/pstore/ram_core.c): buffer_size_add, buffer_start_add, persistent_ram_write. */
struct ring {
	unsigned char *zone;
	unsigned int cap, start, used;
};

static void ring_write(struct ring *r, const unsigned char *s, unsigned int c)
{
	unsigned int start, rem;

	if (c > r->cap) {
		s += c - r->cap;
		c = r->cap;
	}
	if (r->used != r->cap)
		r->used = r->used + c > r->cap ? r->cap : r->used + c;
	start = r->start;
	r->start += c;
	while (r->start >= r->cap)
		r->start -= r->cap;
	rem = r->cap - start;
	if (rem < c) {
		memcpy(r->zone + LINUX_LOG_HDR + start, s, rem);
		s += rem;
		c -= rem;
		start = 0;
	}
	memcpy(r->zone + LINUX_LOG_HDR + start, s, c);
	header(r->zone, LINUX_LOG_SIG, r->start, r->used);
}

static void test_layout(void)
{
	/* Android's ramoops (its DT: 0x90000 at 0x9ba00000, record/console/pmsg 0x20000): two dump records of
	 * 0x28000 (headers at 0x9ba00000 and 0x9ba28000), console 0x9ba50000, pmsg 0x9ba70000. The boot loader's
	 * RAM log: 0x10000 at 0x9ba30000. */
	unsigned long long end = LINUX_LOG_PHYS + LINUX_LOG_SIZE;
	unsigned int off = 0, i;

	check(LINUX_LOG_PHYS >= 0x9ba00000ULL + LINUX_LOG_HDR, "clear of Android's first record header");
	check(end <= 0x9ba28000ULL, "inside Android's first dump record");
	check(LINUX_LOG_PHYS % 4096 == 0 && LINUX_LOG_SIZE % 4096 == 0, "page aligned");
	/* The device tree's ramoops node: reg 0x24000 at 0x9ba04000, record-size 0x4000, console-size 0x20000;
	 * pstore lays out the dump records, then the console. */
	check(LINUX_LOG_PHYS == 0x9ba04000ULL && LINUX_LOG_SIZE == 0x24000, "the ramoops node's first region");
	check(!strcmp(linux_log_zones[0].name, "dmesg") && linux_log_zones[0].size == 0x4000, "one dump record");
	check(!strcmp(linux_log_zones[1].name, "console") && linux_log_zones[1].size == 0x20000, "console zone");
	for (i = 0; i < LINUX_LOG_ZONES; i++) {
		check(linux_log_zones[i].off == off, "zones follow each other");
		off += linux_log_zones[i].size;
	}
	check(off == LINUX_LOG_SIZE, "zones fill the region");
}

static void test_headers(void)
{
	static unsigned char base[LINUX_LOG_SIZE];
	static unsigned char out[0x20000];
	const struct linux_log_zone *z = &linux_log_zones[1];
	unsigned char *zone = base + z->off;
	unsigned int cap = z->size - LINUX_LOG_HDR, sig, start, used;

	memset(base, 'x', sizeof(base));
	header(zone, 0, 0, 10);
	check(linux_log_copy(base, z, out, cap, &sig, &start, &used) == -1, "no signature: invalid");
	header(zone, LINUX_LOG_SIG ^ 1, 0, 10);
	check(linux_log_copy(base, z, out, cap, &sig, &start, &used) == -1, "another signature: invalid");
	header(zone, LINUX_LOG_SIG, 0, cap + 1);
	check(linux_log_copy(base, z, out, cap, &sig, &start, &used) == -1, "size past the capacity: invalid");
	header(zone, LINUX_LOG_SIG, 11, 10);
	check(linux_log_copy(base, z, out, cap, &sig, &start, &used) == -1, "start past the size: invalid");
	header(zone, LINUX_LOG_SIG, 0xffffffffU, 0xffffffffU);
	check(linux_log_copy(base, z, out, cap, &sig, &start, &used) == -1, "all ones: invalid");
	header(zone, LINUX_LOG_SIG, 0, 0);
	check(linux_log_copy(base, z, out, cap, &sig, &start, &used) == 0, "empty: valid, nothing");
	header(zone, LINUX_LOG_SIG, 3, 3);
	memcpy(zone + LINUX_LOG_HDR, "abc", 3);
	check(linux_log_copy(base, z, out, cap, &sig, &start, &used) == 3 && !memcmp(out, "abc", 3),
	      "unwrapped: data from the start");
	check(linux_log_copy(base, z, out, cap - 1, &sig, &start, &used) == -1, "too small an output: refused");
	header(zone, LINUX_LOG_SIG, cap, cap);
	check(linux_log_copy(base, z, out, cap, &sig, &start, &used) == cap, "full, start at the end: valid");
}

static void test_ring(void)
{
	static unsigned char base[LINUX_LOG_SIZE];
	static unsigned char out[0x20000];
	unsigned int z, round;

	srand(557);
	for (z = 0; z < LINUX_LOG_ZONES; z++) {
		const struct linux_log_zone *zz = &linux_log_zones[z];
		unsigned int cap = zz->size - LINUX_LOG_HDR;

		for (round = 0; round < 50; round++) {
			/* Everything written, in order; the zone keeps the last cap bytes of it. */
			unsigned int total = 0, max = 3 * cap, sig, start, used;
			unsigned char *all = malloc(max + cap);
			struct ring r = { base + zz->off, cap, 0, 0 };
			long n;

			memset(base, 0, sizeof(base));
			header(r.zone, LINUX_LOG_SIG, 0, 0);
			while (total < (unsigned int)(rand() % max)) {
				unsigned int c = 1 + rand() % (round % 5 ? 300 : cap + 50), i;

				for (i = 0; i < c; i++)
					all[total + i] = 'a' + rand() % 26;
				ring_write(&r, all + total, c);
				total += c;
				if (total >= max)
					break;
			}
			n = linux_log_copy(base, zz, out, cap, &sig, &start, &used);
			check(n == (long)(total < cap ? total : cap), "ring: length = min(written, capacity)");
			check(n >= 0 && !memcmp(out, all + total - n, n), "ring: the newest bytes, oldest first");
			free(all);
		}
	}
}

static void fuzz(void)
{
	static unsigned char base[LINUX_LOG_SIZE];
	static unsigned char out[0x20000];
	unsigned int i, z, sig, start, used;

	for (i = 0; i < 200000; i++) {
		z = i % LINUX_LOG_ZONES;
		header(base + linux_log_zones[z].off, i % 3 ? LINUX_LOG_SIG : (unsigned int)rand(),
		       rand() % 0x30000, rand() % 0x30000);
		linux_log_copy(base, &linux_log_zones[z], out, linux_log_zones[z].size - LINUX_LOG_HDR,
			       &sig, &start, &used);
	}
}

int main(void)
{
	test_layout();
	test_headers();
	test_ring();
	fuzz();
	printf("%d/%d passed\n", checks - fails, checks);
	return fails != 0;
}
