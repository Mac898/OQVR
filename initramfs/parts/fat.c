// SPDX-License-Identifier: GPL-3.0-or-later
/* Files of a FAT filesystem (12, 16 or 32 bits), read without mounting it: the firmware partition of the audio, video
 * and Wi-Fi processors. Names are taken in lower case, as Android's mount shows them. */
#include "parts.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define DIR_MAX		(1u * MIB)
#define TABLE_MAX	(4u * MIB)

bool fat_open(struct fs *f, struct vol *v)
{
	uint8_t b[512];
	uint32_t sector, reserved, copies, root, total, table;
	uint64_t data;

	*f = (struct fs){ .v = v, .fat = true };
	if (!vol_read(v, 0, b, sizeof(b)))
		return false;
	sector = le16(b + 11);
	reserved = le16(b + 14);
	copies = b[16];
	root = le16(b + 17);
	total = le16(b + 19) ? le16(b + 19) : le32(b + 32);
	table = le16(b + 22) ? le16(b + 22) : le32(b + 36);
	if (b[510] != 0x55 || b[511] != 0xaa || sector < 512 || sector > 4096 || sector & (sector - 1) || !b[13] ||
	    b[13] & (b[13] - 1) || !reserved || !copies || copies > 2 || !total || !table)
		return no("it has no FAT filesystem");
	f->cluster = sector * b[13];
	data = reserved + (uint64_t)copies * table + (root * 32 + sector - 1) / sector;
	if (data >= total || total > v->size / sector || (uint64_t)table * sector > TABLE_MAX)
		return no("its filesystem is damaged or cut off");
	f->clusters = (total - (uint32_t)data) / b[13];
	f->bits = f->clusters < 4085 ? 12 : f->clusters < 65525 ? 16 : 32;
	f->data_at = data * sector;
	f->root_len = root * 32;
	f->root_at = (reserved + (uint64_t)copies * table) * sector;
	f->root_cluster = f->bits == 32 ? le32(b + 44) : 0;
	f->table_len = table * sector;
	if ((uint64_t)(f->clusters + 2) * f->bits / 8 > f->table_len)
		return no("its filesystem is damaged: the table is too short");
	f->table = xalloc(f->table_len + 4);
	if (vol_read(v, (uint64_t)reserved * sector, f->table, f->table_len))
		return true;
	fs_close(f);
	return false;
}

static uint32_t next_cluster(const struct fs *f, uint32_t c)
{
	const uint8_t *t = f->table;

	if (f->bits == 12)
		return le16(t + c + c / 2) >> (c & 1 ? 4 : 0) & 0xfff;
	return f->bits == 16 ? le16(t + 2 * c) : le32(t + 4 * c) & 0x0fffffff;
}

/* A chain of clusters. SIZE: the file's; or, for a directory, NOWHERE: to the chain's end */
static uint8_t *chain_read(struct fs *f, uint32_t c, uint64_t size, size_t max, size_t *n)
{
	uint8_t *out;
	size_t have = 0, room;

	if (size == NOWHERE) {
		uint32_t k = 0;

		for (uint32_t i = c; i >= 2 && i < f->clusters + 2 && k <= max / f->cluster; i = next_cluster(f, i))
			k++;
		size = (uint64_t)k * f->cluster;
	}
	if (size > max) {
		no("it has %llu bytes or more, over %zu", (unsigned long long)size, max);
		return NULL;
	}
	room = size;
	out = xalloc(room + 1);
	while (have < room) {
		size_t k = room - have < f->cluster ? room - have : f->cluster;

		if (c < 2 || c >= f->clusters + 2) {
			no("the filesystem is damaged: a file ends early");
			free(out);
			return NULL;
		}
		if (!vol_read(f->v, f->data_at + (uint64_t)(c - 2) * f->cluster, out + have, k)) {
			free(out);
			return NULL;
		}
		have += k;
		c = next_cluster(f, c);
	}
	*n = room;
	return out;
}

struct entry { char name[256]; bool dir; uint32_t cluster, size; };

/* The next entry of the directory D from *AT on; false at its end */
static bool next_entry(const uint8_t *d, size_t n, size_t *at, struct entry *e)
{
	char lng[261] = "";
	uint8_t sum = 0;
	int want = 0;			/* the long name's next piece; 0: none begun */
	bool whole = false;

	for (; *at + 32 <= n; *at += 32) {
		const uint8_t *p = d + *at;
		char *o = e->name;
		uint8_t s = 0;

		if (!p[0])
			return false;
		if (p[0] == 0xe5) {
			want = 0;
			whole = false;
			continue;
		}
		if ((p[11] & 0x3f) == 0x0f) {		/* a piece of a long name, the last one first */
			static const uint8_t place[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
			int k = p[0] & 0x1f;

			if (p[0] & 0x40) {
				memset(lng, 0, sizeof(lng));
				sum = p[13];
				want = k;
			}
			if (!k || k > 20 || k != want || p[13] != sum) {
				want = 0;
				whole = false;
				continue;
			}
			for (int i = 0; i < 13; i++) {
				uint16_t c = le16(p + place[i]);

				if (!c)
					break;
				lng[13 * (k - 1) + i] = c < 0x20 || c > 0x7e ? '?' : (char)c;
			}
			whole = k == 1;
			want = k - 1;
			continue;
		}
		for (int i = 0; i < 11; i++)
			s = (uint8_t)((s >> 1 | s << 7) + p[i]);
		*at += 32;
		if (p[11] & 0x08 || p[0] == '.') {	/* the volume's name; the directory itself, its parent */
			*at -= 32;
			want = 0;
			whole = false;
			continue;
		}
		if (whole && s == sum && strlen(lng) < sizeof(e->name)) {
			strcpy(e->name, lng);
		} else {
			for (int i = 0; i < 8 && p[i] != ' '; i++)
				*o++ = (char)p[i];
			if (p[8] != ' ')
				*o++ = '.';
			for (int i = 8; i < 11 && p[i] != ' '; i++)
				*o++ = (char)p[i];
			*o = 0;
		}
		for (o = e->name; *o; o++)
			*o = (char)tolower((unsigned char)*o);
		e->dir = p[11] & 0x10;
		e->cluster = le16(p + 26) | (uint32_t)le16(p + 20) << 16;
		e->size = le32(p + 28);
		return true;
	}
	return false;
}

/* The directory at PATH, or with FILE the entry of the last name in it */
static uint8_t *dir_find(struct fs *f, const char *path, struct entry *file, size_t *n)
{
	uint8_t *d;

	if (f->bits == 32) {
		d = chain_read(f, f->root_cluster, NOWHERE, DIR_MAX, n);
	} else {
		*n = f->root_len;
		d = xalloc(f->root_len + 1);
		if (!vol_read(f->v, f->root_at, d, f->root_len)) {
			free(d);
			return NULL;
		}
	}
	while (d && *path) {
		size_t k = strcspn(path, "/"), at = 0;
		struct entry e;
		bool hit = false;

		while (!hit && next_entry(d, *n, &at, &e))
			hit = strlen(e.name) == k && !strncasecmp(e.name, path, k);
		path += k + (path[k] == '/');
		if (!hit || (e.dir ? file && !*path : !file || *path)) {
			no(hit ? "it is not a plain file" : "not there");
			free(d);
			return NULL;
		}
		if (!e.dir) {
			*file = e;
			return d;
		}
		free(d);
		d = chain_read(f, e.cluster, NOWHERE, DIR_MAX, n);
	}
	return d;
}

uint8_t *fat_file(struct fs *f, const char *path, size_t max, size_t *n)
{
	struct entry e = { .dir = true };
	uint8_t *d = dir_find(f, path, &e, n);

	free(d);
	if (!d)
		return NULL;
	return chain_read(f, e.cluster, e.size, max, n);
}

bool fat_names(struct fs *f, const char *path, name_fn fn, void *arg)
{
	size_t n = 0, at = 0;
	uint8_t *d = dir_find(f, path, NULL, &n);
	struct entry e;

	if (!d)
		return false;
	while (next_entry(d, n, &at, &e))
		fn(e.name, arg);
	free(d);
	return true;
}
