// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Android's logical partitions (vendor and others) inside the partition super, and the hash tree that Android's verified
 * boot adds to each. The layouts are Android's liblp (metadata_format.h) and libavb. Nothing is mapped in the kernel:
 * a partition is a list of runs, and reads go through it.
 */
#include "parts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTOR		512u
#define GEOMETRY	0x616c4467u
#define METADATA	0x414c5030u
#define META_MAX	(1u << 20)

void vol_plain(struct vol *v, const struct dev *d)
{
	*v = (struct vol){ .dev = d, .size = d->size, .n_runs = 1, .runs = xalloc(sizeof(struct run)) };
	v->runs[0] = (struct run){ .len = d->size };
}

/* The sum of a structure whose own sum, at AT, counts as zeros */
static bool sum_ok(const uint8_t *p, size_t n, size_t at)
{
	uint8_t *c = xalloc(n), got[32];

	memcpy(c, p, n);
	memset(c + at, 0, 32);
	sha256(c, n, "", 0, got);
	free(c);
	return !memcmp(got, p + at, 32);
}

struct lp_table { const uint8_t *p; uint32_t n, each; };

static bool lp_table(struct lp_table *t, const uint8_t *desc, const uint8_t *tables, uint32_t size, uint32_t least)
{
	uint32_t off = le32(desc);

	*t = (struct lp_table){ .n = le32(desc + 4), .each = le32(desc + 8) };
	if (t->each < least || t->each > size || off > size || t->n > (size - off) / t->each)
		return false;
	t->p = tables + off;
	return true;
}

static bool lp_read(struct vol *v, const struct dev *d, uint64_t at, uint32_t max, const char *name, int slot)
{
	uint8_t *m = xalloc(max), sum[32];
	struct lp_table parts, exts, devs;
	uint32_t head, tables;
	bool ok = false;

	if (!dev_read(d, at, m, max))
		goto out;
	head = le32(m + 8);
	tables = le32(m + 44);
	if (le32(m) != METADATA || le16(m + 4) != 10 || head < 128 || head > max || tables > max - head) {
		no("the table in super has another shape");
		goto out;
	}
	sha256(m + head, tables, "", 0, sum);
	if (!sum_ok(m, head, 12) || memcmp(sum, m + 48, 32) ||
	    !lp_table(&parts, m + 80, m + head, tables, 52) || !lp_table(&exts, m + 92, m + head, tables, 24) ||
	    !lp_table(&devs, m + 116, m + head, tables, 64) || !devs.n) {
		no("the table in super is damaged");
		goto out;
	}
	no("super has no logical partition %s", name);
	for (uint32_t i = 0; i < parts.n; i++) {
		const uint8_t *p = parts.p + i * parts.each;
		uint32_t attr = le32(p + 36), first = le32(p + 40), n = le32(p + 44);
		char is[40];

		/* attributes: 2 the name goes without its slot, 8 disabled */
		snprintf(is, sizeof(is), "%.36s%s", (const char *)p, attr & 2 ? (slot ? "_b" : "_a") : "");
		if (strcmp(is, name))
			continue;
		if (attr & 8 || !n || first > exts.n || n > exts.n - first) {
			no("%s is empty, disabled or damaged in super's table", name);
			goto out;
		}
		v->runs = xalloc(n * sizeof(*v->runs));
		for (uint32_t k = 0; k < n; k++) {
			const uint8_t *e = exts.p + (first + k) * exts.each;
			uint64_t len = le64(e), from = le64(e + 12);
			uint32_t type = le32(e + 8);

			/* type 0: a run of super; 1: zeros */
			if (!len || len > (1ull << 40) || type > 1 ||
			    (!type && (le32(e + 20) || from > d->size / SECTOR || len > d->size / SECTOR - from))) {
				no("%s has a part that is not in super", name);
				goto out;
			}
			v->runs[v->n_runs++] = (struct run){ v->size, len * SECTOR, type ? NOWHERE : from * SECTOR };
			v->size += len * SECTOR;
		}
		ok = true;
		break;
	}
out:
	free(m);
	return ok;
}

bool vol_logical(struct vol *v, const struct dev *d, const char *name, int slot)
{
	uint8_t g[BLOCK];
	uint32_t max = 0, slots = 0;

	*v = (struct vol){ .dev = d };
	/* The geometry is there twice, and so is each slot's table */
	for (int copy = 0; copy < 2 && !max; copy++) {
		if (!dev_read(d, BLOCK * (1 + copy), g, BLOCK))
			return false;
		if (le32(g) == GEOMETRY && le32(g + 4) >= 52 && le32(g + 4) <= BLOCK && sum_ok(g, le32(g + 4), 8)) {
			max = le32(g + 40);
			slots = le32(g + 44);
		}
	}
	if (!max)
		return no("super has no table that this program knows");
	if (max < SECTOR || max > META_MAX || (uint32_t)slot >= slots || slots > 8)
		return no("super's table has no room for this slot");
	for (int copy = 0; copy < 2; copy++) {
		vol_free(v);
		v->dev = d;
		if (lp_read(v, d, 3 * BLOCK + (uint64_t)(copy * slots + slot) * max, max, name, slot)) {
			if (copy)
				note("super: the first copy of its table is damaged, the second is used");
			return true;
		}
	}
	vol_free(v);
	return false;
}

static bool raw_read(struct vol *v, uint64_t at, uint8_t *buf, size_t n)
{
	if (at > v->size || n > v->size - at)
		return no("a read behind its end");
	for (uint32_t i = 0; i < v->n_runs && n; i++) {
		const struct run *r = v->runs + i;
		size_t k;

		if (at >= r->at + r->len)
			continue;
		k = r->at + r->len - at < n ? r->at + r->len - at : n;
		if (r->from == NOWHERE)
			memset(buf, 0, k);
		else if (!dev_read(v->dev, r->from + (at - r->at), buf, k))
			return false;
		at += k;
		buf += k;
		n -= k;
	}
	return true;
}

/* ---- the hash tree ---- */
#define LEVELS 6
struct tree {
	uint64_t data;				/* blocks it covers */
	uint64_t level[LEVELS];			/* where each level starts; 0 has the data blocks' sums */
	int levels;
	uint32_t digest, stride, n_salt;	/* a sum's bytes, and with its padding */
	uint8_t salt[64], top[32];
	uint64_t have[LEVELS];			/* the block kept of each level, checked; NOWHERE: none */
	uint8_t kept[LEVELS][BLOCK];
};

static void tree_sum(const struct tree *t, const uint8_t *block, uint8_t out[32])
{
	if (t->digest == 20)
		sha1(t->salt, t->n_salt, block, BLOCK, out);
	else
		sha256(t->salt, t->n_salt, block, BLOCK, out);
}

/* The hash block NR of LEVEL, checked against the level above it */
static const uint8_t *tree_block(struct vol *v, int level, uint64_t nr)
{
	struct tree *t = v->tree;
	uint32_t per = BLOCK / t->stride;
	const uint8_t *want = t->top, *up;
	uint8_t got[32];

	if (t->have[level] == nr)
		return t->kept[level];
	if (level + 1 < t->levels) {
		if (!(up = tree_block(v, level + 1, nr / per)))
			return NULL;
		want = up + nr % per * t->stride;
	}
	t->have[level] = NOWHERE;
	if (!raw_read(v, t->level[level] + nr * BLOCK, t->kept[level], BLOCK))
		return NULL;
	tree_sum(t, t->kept[level], got);
	if (memcmp(got, want, t->digest)) {
		no("its hash tree is damaged");
		return NULL;
	}
	t->have[level] = nr;
	return t->kept[level];
}

bool vol_tree(struct vol *v, bool *has)
{
	uint8_t foot[64], *m = NULL;
	uint64_t at, size, auth, aux, off, len;
	struct tree *t = NULL;

	*has = false;
	if (v->size < BLOCK || v->size % BLOCK)
		return no("it has an odd size");
	if (!raw_read(v, v->size - 64, foot, 64))
		return false;
	if (memcmp(foot, "AVBf", 4))
		return true;
	at = be64(foot + 20);
	size = be64(foot + 28);
	if (size < 256 || size > MIB || at > v->size || size > v->size - at)
		return no("its verified boot footer is damaged");
	m = xalloc(size);
	t = xalloc(sizeof(*t));
	if (!raw_read(v, at, m, size))
		goto out;
	auth = be64(m + 12);
	aux = be64(m + 20);
	off = be64(m + 96);
	len = be64(m + 104);
	no("its verified boot data is damaged");
	if (memcmp(m, "AVB0", 4) || auth > size - 256 || aux > size - 256 - auth || off > aux || len > aux - off)
		goto out;
	for (const uint8_t *d = m + 256 + auth + off, *end = d + len; end - d >= 16; ) {
		uint64_t body = be64(d + 8), blocks[LEVELS], n;
		const char *alg = (const char *)d + 72;
		uint32_t n_name, n_salt, n_top;

		if (body > (uint64_t)(end - d) - 16)
			goto out;
		if (be64(d) != 1) {		/* 1: a hash tree */
			d += 16 + body;
			continue;
		}
		if (body < 164)
			goto out;
		n_name = be32(d + 104);
		n_salt = be32(d + 108);
		n_top = be32(d + 112);
		t->digest = !strncmp(alg, "sha1", 32) ? 20 : !strncmp(alg, "sha256", 32) ? 32 : 0;
		t->stride = 32;
		if (be32(d + 16) != 1 || be32(d + 44) != BLOCK || be32(d + 48) != BLOCK || n_top != t->digest || !n_top ||
		    n_salt > sizeof(t->salt) || (uint64_t)n_name + n_salt + n_top > body - 164 ||
		    be64(d + 20) % BLOCK || !be64(d + 20) || be64(d + 20) > v->size || be64(d + 28) > v->size) {
			no("its hash tree has another shape");
			goto out;
		}
		t->n_salt = n_salt;
		memcpy(t->salt, d + 180 + n_name, n_salt);
		memcpy(t->top, d + 180 + n_name + n_salt, n_top);
		t->data = n = be64(d + 20) / BLOCK;
		do {
			if (t->levels == LEVELS)
				goto out;
			n = (n + BLOCK / t->stride - 1) / (BLOCK / t->stride);
			t->have[t->levels] = NOWHERE;
			blocks[t->levels++] = n;
		} while (n > 1);
		/* the top level comes first */
		n = be64(d + 28);
		for (int l = t->levels - 1; l >= 0; l--) {
			t->level[l] = n;
			n += blocks[l] * BLOCK;
		}
		free(m);
		v->tree = t;
		*has = true;
		return true;
	}
	no("its verified boot data has no hash tree");
out:
	free(m);
	free(t);
	return false;
}

bool vol_read(struct vol *v, uint64_t at, void *buf, size_t n)
{
	uint8_t b[BLOCK], got[32], *to = buf;
	struct tree *t = v->tree;

	if (!t)
		return raw_read(v, at, buf, n);
	while (n) {
		uint64_t nr = at / BLOCK;
		size_t in = at % BLOCK, k = BLOCK - in < n ? BLOCK - in : n;
		uint32_t per = BLOCK / t->stride;
		const uint8_t *sums;

		if (nr >= t->data)
			return no("a read behind what its hash tree covers");
		if (!raw_read(v, nr * BLOCK, b, BLOCK) || !(sums = tree_block(v, 0, nr / per)))
			return false;
		tree_sum(t, b, got);
		if (memcmp(got, sums + nr % per * t->stride, t->digest))
			return no("block %llu does not fit its hash tree", (unsigned long long)nr);
		memcpy(to, b + in, k);
		to += k;
		at += k;
		n -= k;
	}
	return true;
}

void vol_free(struct vol *v)
{
	free(v->runs);
	free(v->tree);
	*v = (struct vol){ 0 };
}
