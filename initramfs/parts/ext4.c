// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Files of an ext4 filesystem, read without mounting it. Android was stopped by the jump, not shut down, so the newest
 * state of persist is often still in its journal. A mount would write that into place. Here the journal is only read:
 * for every block of a finished transaction its place in the journal is kept in memory, and reads of that block go
 * there. That is the state Android's own next mount will make; the partition stays as it is, and Android does its own
 * replay later. (Layouts: the kernel's fs/ext4/ext4.h and include/linux/jbd2.h.)
 */
#include "parts.h"
#include <stdlib.h>
#include <string.h>

#define DIR_MAX		(4u * MIB)
#define JOURNAL_MAX	(1u << 17)	/* blocks */

/*
 * Incompatible features: file types, journal to replay, extents, 64 bit, MMP, flexible groups, large xattrs, checksum
 * seed, large directories, encryption and case folding (of single files and directories)
 */
#define KNOWN (0x2 | 0x4 | 0x40 | 0x80 | 0x100 | 0x200 | 0x400 | 0x2000 | 0x4000 | 0x10000 | 0x20000)
#define RECOVER 0x4

struct moved {
	uint64_t nr, to;
	uint32_t order;
	bool escaped;			/* its first four bytes were the journal's magic number */
};

static const uint8_t MAGIC[4] = {0xc0, 0x3b, 0x39, 0x98};

static bool block_raw(struct fs *f, uint64_t nr, void *buf)
{
	if (nr >= f->blocks)
		return no("the filesystem is damaged: block %llu is behind its end", (unsigned long long)nr);
	return vol_read(f->v, nr * f->bs, buf, f->bs);
}

static bool block_read(struct fs *f, uint64_t nr, uint8_t *buf)
{
	uint32_t lo = 0, hi = f->n_moved;

	while (lo < hi) {
		uint32_t mid = (lo + hi) / 2;

		if (f->moved[mid].nr < nr)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo == f->n_moved || f->moved[lo].nr != nr)
		return block_raw(f, nr, buf);
	if (!block_raw(f, f->moved[lo].to, buf))
		return false;
	if (f->moved[lo].escaped)
		memcpy(buf, MAGIC, 4);
	return true;
}

/* ---- inodes ---- */
struct inode {
	uint32_t mode, flags;
	uint64_t size;
	uint8_t block[60];
};

static bool inode_read(struct fs *f, uint32_t nr, struct inode *in)
{
	uint8_t *b = xalloc(f->bs), *p;
	uint64_t table, at;
	bool ok = false;

	if (!nr || nr > f->inodes) {
		no("the filesystem is damaged: inode %u", nr);
		goto out;
	}
	at = (uint64_t)((nr - 1) / f->inodes_per_group) * f->desc_size;
	if (!block_read(f, f->first_block + 1 + at / f->bs, b))
		goto out;
	p = b + at % f->bs;
	table = le32(p + 8) | (f->desc_size >= 64 ? (uint64_t)le32(p + 40) << 32 : 0);
	at = (uint64_t)((nr - 1) % f->inodes_per_group) * f->inode_size;
	if (table >= f->blocks) {
		no("the filesystem is damaged: the table of inode %u", nr);
		goto out;
	}
	if (!block_read(f, table + at / f->bs, b))
		goto out;
	p = b + at % f->bs;
	in->mode = le16(p);
	in->flags = le32(p + 32);
	in->size = le32(p + 4) | (uint64_t)le32(p + 108) << 32;
	memcpy(in->block, p + 40, 60);
	ok = true;
out:
	free(b);
	return ok;
}

/* The old way: 12 blocks, then one, two or three levels of lists. B: a block's room */
static bool list_block(struct fs *f, const struct inode *in, uint64_t n, uint8_t *b, uint64_t *at)
{
	uint32_t per = f->bs / 4;
	uint64_t span = 1;
	int level;

	if (n < 12) {
		*at = le32(in->block + 4 * n);
		return true;
	}
	n -= 12;
	for (level = 1; level <= 3; level++) {
		span *= per;
		if (n < span)
			break;
		n -= span;
	}
	if (level > 3)
		return no("the filesystem is damaged: a file is too long");
	*at = le32(in->block + 4 * (11 + level));
	while (level-- && *at) {
		span /= per;
		if (!block_read(f, *at, b))
			return false;
		*at = le32(b + 4 * (n / span));
		n %= span;
	}
	return true;
}

static bool extent_block(struct fs *f, const struct inode *in, uint32_t nr, uint8_t *b, uint64_t *at)
{
	const uint8_t *p = in->block;
	uint32_t room = sizeof(in->block), above = 6;

	for (;;) {
		uint32_t n = le16(p + 2), level = le16(p + 6);
		const uint8_t *hit = NULL;

		if (le16(p) != 0xf30a || n > room / 12 - 1 || level >= above)
			return no("the filesystem is damaged: a file's list of blocks");
		for (uint32_t i = 1; i <= n && le32(p + 12 * i) <= nr; i++)
			hit = p + 12 * i;
		if (!hit)
			return true;
		if (!level) {
			uint32_t len = le16(hit + 4), in_run = nr - le32(hit);

			/* over 32768: space set aside, never written; it reads as zeros */
			if (len <= 32768 && in_run < len)
				*at = (le32(hit + 8) | (uint64_t)le16(hit + 6) << 32) + in_run;
			return true;
		}
		above = level;
		if (!block_read(f, le32(hit + 4) | (uint64_t)le16(hit + 8) << 32, b))
			return false;
		p = b;
		room = f->bs;
	}
}

/* Where block NR of a file is; 0: a hole */
static bool inode_block(struct fs *f, const struct inode *in, uint32_t nr, uint64_t *at)
{
	uint8_t *b = xalloc(f->bs);
	bool ok;

	*at = 0;
	ok = in->flags & 0x80000 ? extent_block(f, in, nr, b, at) : list_block(f, in, nr, b, at);
	free(b);
	return ok;
}

static uint8_t *inode_data(struct fs *f, const struct inode *in, size_t max, size_t *n)
{
	uint8_t *out, *b;
	uint64_t at;

	if (in->flags & (0x800 | 0x10000000)) {
		no("it is encrypted, or kept in a way this program does not know");
		return NULL;
	}
	if (in->size > max) {
		no("it has %llu bytes, more than %zu", (unsigned long long)in->size, max);
		return NULL;
	}
	*n = in->size;
	out = xalloc(*n + 1);
	b = xalloc(f->bs);
	for (size_t done = 0; done < *n; done += f->bs) {
		if (!inode_block(f, in, done / f->bs, &at) || (at && !block_read(f, at, b))) {
			free(out);
			free(b);
			return NULL;
		}
		if (at)
			memcpy(out + done, b, *n - done < f->bs ? *n - done : f->bs);
	}
	free(b);
	return out;
}

/* ---- directories ---- */
/* Every entry, or with WANT the inode of that one name (0: not there) */
static bool dir_walk(struct fs *f, const struct inode *dir, const char *want, uint32_t *found, name_fn fn, void *arg)
{
	size_t n = 0;
	uint8_t *d = inode_data(f, dir, DIR_MAX, &n);
	bool ok = false;

	if (!d)
		return false;
	for (size_t base = 0; base + f->bs <= n; base += f->bs)
		for (size_t at = 0; at < f->bs; ) {
			const uint8_t *e = d + base + at;
			uint32_t len = f->bs - at >= 8 ? le16(e + 4) : 0, k = len ? e[6] : 0;
			char name[256];

			if (len < 8 || len % 4 || len > f->bs - at || k > len - 8) {
				no("the filesystem is damaged: a directory");
				goto out;
			}
			memcpy(name, e + 8, k);
			name[k] = 0;
			if (le32(e) && k && strlen(name) == k) {
				if (want && !strcmp(name, want)) {
					*found = le32(e);
					ok = true;
					goto out;
				}
				if (fn && strcmp(name, ".") && strcmp(name, ".."))
					fn(name, arg);
			}
			at += len;
		}
	ok = true;
out:
	free(d);
	return ok;
}

static bool path_find(struct fs *f, const char *path, struct inode *in)
{
	uint32_t nr = 2;

	if (!inode_read(f, nr, in))
		return false;
	while (*path) {
		size_t k = strcspn(path, "/");
		char name[256];

		if ((in->mode & 0xf000) != 0x4000 || k > 255)
			return no("not there");
		memcpy(name, path, k);
		name[k] = 0;
		nr = 0;
		if (!dir_walk(f, in, name, &nr, NULL, NULL))
			return false;
		if (!nr)
			return no("not there");
		if (!inode_read(f, nr, in))
			return false;
		path += k + (path[k] == '/');
	}
	return true;
}

uint8_t *ext4_file(struct fs *f, const char *path, size_t max, size_t *n)
{
	struct inode in;

	if (!path_find(f, path, &in))
		return NULL;
	if ((in.mode & 0xf000) != 0x8000) {
		no("it is not a plain file");
		return NULL;
	}
	return inode_data(f, &in, max, n);
}

bool ext4_names(struct fs *f, const char *path, name_fn fn, void *arg)
{
	struct inode in;

	if (!path_find(f, path, &in))
		return false;
	if ((in.mode & 0xf000) != 0x4000)
		return no("it is not a directory");
	return dir_walk(f, &in, NULL, NULL, fn, arg);
}

/* ---- the journal ---- */
struct journal {
	struct fs *f;
	struct inode in;
	uint32_t first, end;			/* its blocks: the log is first to end - 1, in a ring */
	uint32_t features, seed, tail;		/* tail: bytes of a block's own sum at its end */
	uint32_t n_moved, room;
	struct revoked { uint64_t nr; uint32_t id; } *revoked;
	uint32_t n_revoked, room_revoked;
};
#define J_REVOKE 0x1
#define J_64BIT 0x2
#define J_SUM2 0x8
#define J_SUM3 0x10

static bool j_at(struct journal *j, uint32_t nr, uint64_t *at)
{
	if (!inode_block(j->f, &j->in, nr, at))
		return false;
	return *at || no("the journal is damaged: block %u is missing", nr);
}

static uint32_t j_next(const struct journal *j, uint32_t nr, uint32_t by)
{
	uint64_t to = (uint64_t)nr + by;

	return to >= j->end ? (uint32_t)(to - j->end + j->first) : (uint32_t)to;
}

/* A block's own sum, four bytes at AT that count as zeros */
static bool j_sum_ok(const struct journal *j, uint8_t *b, uint32_t at)
{
	uint8_t was[4];
	uint32_t got;

	if (!j->tail)
		return true;
	memcpy(was, b + at, 4);
	memset(b + at, 0, 4);
	got = crc32c(j->seed, b, j->f->bs);
	memcpy(b + at, was, 4);
	return got == be32(was);
}

static bool j_data_ok(struct journal *j, const uint8_t *tag, uint32_t id, uint64_t at)
{
	uint8_t *b, seq[4] = {id >> 24, id >> 16, id >> 8, id};
	bool ok;
	uint32_t got;

	if (!j->tail)
		return true;
	b = xalloc(j->f->bs);
	ok = block_raw(j->f, at, b);
	got = crc32c(crc32c(j->seed, seq, 4), b, j->f->bs);
	free(b);
	return ok && (j->features & J_SUM3 ? got == be32(tag + 12) : (got & 0xffff) == be16(tag + 4));
}

/*
 * The tags of a descriptor block, one per block that follows it. With APPLY those blocks are put on the list, unless a
 * later or the same transaction revoked them. Returns how many there are, -1 for damage.
 */
static int64_t j_tags(struct journal *j, const uint8_t *d, uint32_t nr, uint32_t id, bool apply)
{
	uint32_t size = j->features & J_SUM3 ? 16 : 8 + (j->features & J_SUM2 ? 2 : 0) + (j->features & J_64BIT ? 4 : 0);
	uint32_t at = 12, n = 0, flags;

	do {
		const uint8_t *tag = d + at;
		uint64_t to;
		bool skip;

		if (at + size > j->f->bs - j->tail)
			break;			/* the block is full: as good as a last tag */
		n++;
		flags = j->features & J_SUM3 ? be32(tag + 4) : be16(tag + 6);
		to = be32(tag) | (j->features & J_64BIT ? (uint64_t)be32(tag + 8) << 32 : 0);
		at += size + (flags & 2 ? 0 : 16);	/* without flag 2 a UUID follows */
		skip = !apply || flags & 4;		/* 4: deleted */
		for (uint32_t i = 0; i < j->n_revoked && !skip; i++)
			skip = j->revoked[i].nr == to && (int32_t)(j->revoked[i].id - id) >= 0;
		if (!skip) {
			struct moved *m = j->f->moved + j->n_moved;

			if (j->n_moved == j->room) {
				no("the journal holds more than fits into it");
				return -1;
			}
			*m = (struct moved){ .nr = to, .order = j->n_moved, .escaped = flags & 1 };
			if (!j_at(j, j_next(j, nr, n), &m->to))
				return -1;
			if (!j_data_ok(j, tag, id, m->to)) {
				no("the journal is damaged: a block of transaction %u", id);
				return -1;
			}
			j->n_moved++;
		}
	} while (!(flags & 8));
	return n;
}

static bool j_revokes(struct journal *j, const uint8_t *b, uint32_t id)
{
	uint32_t end = be32(b + 12), each = j->features & J_64BIT ? 8 : 4;

	if (end < 16 || end > j->f->bs - j->tail)
		return no("the journal is damaged: a revoke block");
	for (uint32_t at = 16; at + each <= end; at += each) {
		if (j->n_revoked == j->room_revoked) {
			struct revoked *more = xalloc((j->room_revoked + 1024) * 2 * sizeof(*more));

			if (j->n_revoked)
				memcpy(more, j->revoked, j->n_revoked * sizeof(*more));
			free(j->revoked);
			j->revoked = more;
			j->room_revoked = (j->room_revoked + 1024) * 2;
		}
		j->revoked[j->n_revoked++] = (struct revoked){ each == 8 ? be64(b + at) : be32(b + at), id };
	}
	return true;
}

static int by_block(const void *a, const void *b)
{
	const struct moved *x = a, *y = b;

	return x->nr != y->nr ? (x->nr < y->nr ? -1 : 1) : x->order < y->order ? -1 : 1;
}

/* PASS 0 finds the last finished transaction, 1 its revokes, 2 the blocks. As the kernel's recovery does. */
static bool j_pass(struct journal *j, int pass, uint32_t start, uint32_t first_id, uint32_t *end_id)
{
	uint8_t *b = xalloc(j->f->bs);
	uint32_t nr = start, id = first_id;
	uint64_t seen = 0;
	bool ok = false;

	while ((pass == 0 || id != *end_id) && seen++ <= j->end) {
		uint32_t kind;
		uint64_t at;
		int64_t n = 0;

		if (!j_at(j, nr, &at) || !block_raw(j->f, at, b))
			goto out;
		if (memcmp(b, MAGIC, 4) || be32(b + 8) != id)
			break;
		kind = be32(b + 4);
		/* 1 a list of blocks, 2 the transaction's end, 5 revoked blocks; anything else ends the log */
		if ((kind != 1 && kind != 2 && kind != 5) || !j_sum_ok(j, b, kind == 2 ? 16 : j->f->bs - 4))
			break;
		if (kind == 1 && (n = j_tags(j, b, nr, id, pass == 2)) < 0)
			goto out;
		if (kind == 5 && pass == 1 && !j_revokes(j, b, id))
			goto out;
		if (kind == 2)
			id++;
		seen += n;
		nr = j_next(j, nr, 1 + n);
	}
	if (pass == 0)
		*end_id = id;
	else if (id != *end_id) {
		no("the journal does not read alike twice");
		goto out;
	}
	ok = true;
out:
	free(b);
	return ok;
}

static bool journal_read(struct fs *f, uint32_t inode)
{
	struct journal j = { .f = f };
	uint8_t *b = xalloc(f->bs);
	uint32_t start, id, end_id = 0, kept = 0;
	uint64_t at;
	bool ok = false;

	if (!inode_read(f, inode, &j.in) || !j_at(&j, 0, &at) || !block_raw(f, at, b))
		goto out;
	start = be32(b + 28);
	id = be32(b + 24);
	j.first = be32(b + 20);
	j.end = be32(b + 16);
	if (memcmp(b, MAGIC, 4) || (be32(b + 4) != 4 && be32(b + 4) != 3) || be32(b + 12) != f->bs ||
	    !j.first || j.first >= j.end || j.end > JOURNAL_MAX || (start && (start < j.first || start >= j.end)) ||
	    (uint64_t)j.end * f->bs > j.in.size) {
		no("its journal has another shape");
		goto out;
	}
	if (be32(b + 4) == 4)
		j.features = be32(b + 40);
	if (j.features & ~(J_REVOKE | J_64BIT | J_SUM2 | J_SUM3) || (j.features & J_SUM2 && j.features & J_SUM3)) {
		no("its journal has features this program does not know (%#x)", j.features);
		goto out;
	}
	if (j.features & (J_SUM2 | J_SUM3)) {
		j.tail = 4;
		j.seed = crc32c(~0u, b + 48, 16);
	}
	if (!start) {
		ok = true;
		goto out;
	}
	j.room = j.end;
	f->moved = xalloc(j.room * sizeof(*f->moved));
	for (int pass = 0; pass < 3; pass++)
		if (!j_pass(&j, pass, start, id, &end_id))
			goto out;
	/* The newest place of each block */
	qsort(f->moved, j.n_moved, sizeof(*f->moved), by_block);
	for (uint32_t i = 0; i < j.n_moved; i++)
		if (i + 1 == j.n_moved || f->moved[i + 1].nr != f->moved[i].nr)
			f->moved[kept++] = f->moved[i];
	f->n_moved = kept;
	note("%s was not closed: %u transactions with %u blocks read from its journal, nothing written", f->v->dev->name,
	     end_id - id, kept);
	ok = true;
out:
	free(j.revoked);
	free(b);
	return ok;
}

/* ---- */
static bool super_read(struct fs *f, const uint8_t sb[1024])
{
	uint32_t shift = le32(sb + 24), incompat = le32(sb + 96);

	if (le16(sb + 56) != 0xef53)
		return no("it has no ext4 filesystem");
	if (incompat & ~KNOWN)
		return no("its filesystem has features this program does not know (%#x)", incompat & ~KNOWN);
	f->bs = shift <= 2 ? 1024u << shift : 0;
	f->blocks = le32(sb + 4) | (incompat & 0x80 ? (uint64_t)le32(sb + 0x150) << 32 : 0);
	f->inodes = le32(sb);
	f->first_block = le32(sb + 20);
	f->inodes_per_group = le32(sb + 40);
	f->inode_size = le32(sb + 76) ? le16(sb + 88) : 128;
	f->desc_size = incompat & 0x80 ? le16(sb + 254) : 32;
	if (!f->bs || !f->inodes_per_group || f->inode_size < 128 || f->inode_size > f->bs ||
	    f->inode_size & (f->inode_size - 1) || f->desc_size < 32 || f->desc_size > f->bs ||
	    f->desc_size & (f->desc_size - 1) || f->first_block > 1 || f->blocks > f->v->size / f->bs)
		return no("its filesystem is damaged or cut off");
	return true;
}

bool ext4_open(struct fs *f, struct vol *v)
{
	uint8_t sb[1024], *b;
	uint32_t inode;
	bool ok;

	*f = (struct fs){ .v = v };
	if (!vol_read(v, 1024, sb, sizeof(sb)) || !super_read(f, sb))
		return false;
	if (!(le32(sb + 96) & RECOVER))
		return true;
	inode = le32(sb + 224);
	if (!inode || le32(sb + 228))
		return no("its journal is elsewhere");
	/* The superblock may be in the journal too */
	b = xalloc(f->bs);
	ok = journal_read(f, inode) && block_read(f, 1024 / f->bs, b);
	if (ok)
		memcpy(sb, b + 1024 % f->bs, sizeof(sb));
	free(b);
	if (ok && super_read(f, sb))
		return true;
	fs_close(f);
	return false;
}

void fs_close(struct fs *f)
{
	free(f->moved);
	free(f->table);
	*f = (struct fs){ 0 };
}
