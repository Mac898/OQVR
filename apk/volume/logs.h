/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * `oqvr-volume logs`: the session logs Linux keeps on the volume (rootfs/logsave), read in Android for the app's
 * report. Included by oqvr-volume.c only.
 *
 * Read only: the volume's file is opened O_RDONLY and never pinned, mounted, attached or written, and the
 * filesystem's journal is not replayed. Android cannot mount the file (a canary sits at both ends of every 2 MiB
 * group), so this reads ext4 itself, and only what it needs: from the root directory to LOGS_PATH, then each session's
 * files.
 *
 * Nothing is taken on trust. The volume must have /data/app's encryption policy and a volume's size; both canaries of
 * a group are checked before anything in it is used; the filesystem must have metadata checksums and no feature
 * unknown here; and the checksum of the superblock and of every group descriptor, inode, extent block and directory
 * block read must match. Otherwise it stops with the reason. After an unclean end some metadata may be up to a minute
 * old and point at blocks that were given to another file since: so a log's blocks count only when each one names its
 * session, file and number and matches its own CRC-32C (the format: rootfs/logsave/oqvr-logsave.c). No other file's
 * contents can reach the output that way. SteamVR's logs, which Linux keeps on the volume too, are not for the report:
 * they are in another directory than LOGS_PATH, and their blocks have another magic, so they are refused even here.
 *
 * Output: a section per file, the newest session first, in the form of after.sh's sections (`OQVR_REPORT_BEGIN
 * NAME`, each line behind a `|`, `OQVR_REPORT_END NAME`) with NAME = logN-FILE (N = 1 the newest), at most
 * LOGS_OUT_MAX in all: a session that does not fit whole is left out and named. Whole lines only, so that a cut never
 * hides half a name or key from the app's redaction. Unredacted: the app redacts every section before it keeps it.
 */
#ifndef OQVR_VOLUME_LOGS_H
#define OQVR_VOLUME_LOGS_H

#define LOGS_PATH	{"var-lib", "oqvr", "sessions"}
#define LOGS_OUT_MAX	(7u << 20)
#define LOGS_SESSIONS	8
#define LOGS_FILES	16
#define LOGS_FILE_BLOCKS 1024u		/* of 4 KiB: more than any file the writer makes */
#define LOGS_DIR_MAX	(1u << 20)
/*
 * All one run may handle, in bytes read (canaries too) and 8 for each block an extent maps: four times what the writer
 * keeps in all (32 MiB). It reads at most 32 MiB of logs, and 64 MiB of canaries if every block were in a group of its
 * own. A crafted filesystem that names one block over and over ends here, after some 15 s, not never.
 */
#define LOGS_WORK_MAX	(128ull << 20)
#define LOGS_HDR	80u
#define LOGS_TEXT	(VOL_BLOCK - LOGS_HDR)
#define LOGS_NAME	24

#define EXT4_INCOMPAT_KNOWN	(0x2u | 0x4u | 0x40u | 0x80u | 0x200u | 0x2000u)
#define EXT4_INCOMPAT_FILETYPE	0x2u
#define EXT4_INCOMPAT_RECOVER	0x4u
#define EXT4_INCOMPAT_EXTENTS	0x40u
#define EXT4_INCOMPAT_64BIT	0x80u
#define EXT4_INCOMPAT_CSUM_SEED	0x2000u
#define EXT4_RO_BIGALLOC	0x200u
#define EXT4_RO_METADATA_CSUM	0x400u
#define EXT4_INDEX_FL		0x1000u
#define EXT4_EXTENTS_FL		0x80000u
#define EXT4_INLINE_FL		0x10000000u

static struct {
	int fd;
	uint64_t n_groups, bytes;	/* the volume's groups, the size of what lies between the canaries */
	uint8_t nonce[16], *seen;	/* a bit per group whose canaries matched */
	uint32_t bs, seed, ipg, isize, dsize, first;
	uint64_t blocks, work;
	char why[160];
} lv;

struct logs_inode {
	uint8_t raw[4096];
	uint32_t seed, flags;
	uint64_t size;
	int dir;
};

static int logs_bad(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(lv.why, sizeof(lv.why), fmt, ap);
	va_end(ap);
	return -1;
}

static uint32_t get16(const uint8_t *p)
{
	return p[0] | p[1] << 8;
}

/* @n more bytes of work; -1 past the bound, for the rest of the run */
static int logs_work(uint64_t n)
{
	lv.work += n;
	return lv.work <= LOGS_WORK_MAX ? 0 :
	       logs_bad("more than %llu MiB of work for the logs, the most a sound volume needs",
			LOGS_WORK_MAX >> 20);
}

/* Bytes of the filesystem's device: the volume's blocks without the first and last of each group */
static int logs_dev(uint64_t off, uint8_t *buf, size_t n)
{
	const uint32_t per = VOL_GROUP_BLOCKS - 2;

	if (off > lv.bytes || n > lv.bytes - off)
		return logs_bad("a block past the end of the volume");
	while (n) {
		uint64_t b = off / VOL_BLOCK, g = b / per;
		size_t in = off % VOL_BLOCK, k = VOL_BLOCK - in < n ? VOL_BLOCK - in : n;
		uint8_t c[VOL_BLOCK];
		int r;

		for (uint32_t w = 0; w < 2 && !(lv.seen[g / 8] >> g % 8 & 1); w++) {
			if (logs_work(VOL_BLOCK))
				return -1;
			r = read_full(lv.fd, c, VOL_BLOCK, g * VOL_GROUP_BYTES + (w ? VOL_GROUP_BYTES - VOL_BLOCK : 0));
			if (r)
				return logs_bad("read: %s", strerror(-r));
			if (!vol_canary_ok(c, w, g, lv.n_groups, lv.nonce))
				return logs_bad("canary of group %llu does not match", (unsigned long long)g);
		}
		lv.seen[g / 8] |= 1 << g % 8;
		if (logs_work(k))
			return -1;
		r = read_full(lv.fd, buf, k, g * VOL_GROUP_BYTES + (b % per + 1) * VOL_BLOCK + in);
		if (r)
			return logs_bad("read: %s", strerror(-r));
		off += k;
		buf += k;
		n -= k;
	}
	return 0;
}

static int logs_block(uint64_t b, uint8_t *buf)
{
	if (!b || b >= lv.blocks)
		return logs_bad("block %llu is outside the filesystem", (unsigned long long)b);
	return logs_dev(b * lv.bs, buf, lv.bs);
}

static int logs_super(int *unclean)
{
	uint8_t s[1024];
	uint32_t incompat, ro, log;

	if (logs_dev(1024, s, sizeof(s)))
		return -1;
	if (get16(s + 0x38) != 0xef53)
		return logs_bad("no ext4 filesystem on it (Linux never mounted it)");
	incompat = vol_get32(s + 0x60);
	ro = vol_get32(s + 0x64);
	if (!(ro & EXT4_RO_METADATA_CSUM) || s[0x175] != 1)
		return logs_bad("the filesystem has no metadata checksums");
	if (vol_crc32c_update(~0u, s, 0x3fc) != vol_get32(s + 0x3fc))
		return logs_bad("the superblock's checksum does not match");
	if ((incompat & ~EXT4_INCOMPAT_KNOWN) || (ro & EXT4_RO_BIGALLOC) || !(incompat & EXT4_INCOMPAT_EXTENTS) ||
	    !(incompat & EXT4_INCOMPAT_FILETYPE))
		return logs_bad("filesystem features %#x/%#x are not known here", incompat, ro);
	log = vol_get32(s + 0x18);
	lv.bs = log <= 2 ? 1024u << log : 0;
	lv.first = vol_get32(s + 0x14);
	lv.ipg = vol_get32(s + 0x28);
	lv.isize = get16(s + 0x58);
	lv.dsize = incompat & EXT4_INCOMPAT_64BIT ? get16(s + 0xfe) : 32;
	lv.blocks = vol_get32(s + 4) | (incompat & EXT4_INCOMPAT_64BIT ? (uint64_t)vol_get32(s + 0x150) << 32 : 0);
	if (!lv.bs || !lv.ipg || lv.isize < 128 || lv.isize > lv.bs || lv.isize & (lv.isize - 1) || lv.dsize < 32 ||
	    lv.dsize > 1024 || lv.dsize & (lv.dsize - 1) || lv.first > 1 || lv.blocks > lv.bytes / lv.bs)
		return logs_bad("the superblock's sizes make no sense");
	lv.seed = incompat & EXT4_INCOMPAT_CSUM_SEED ? vol_get32(s + 0x270) : vol_crc32c_update(~0u, s + 0x68, 16);
	*unclean = !!(incompat & EXT4_INCOMPAT_RECOVER);
	return 0;
}

static int logs_inode(uint32_t ino, struct logs_inode *i)
{
	static const uint8_t zero[2];
	uint32_t g, crc, want, hi;
	uint8_t d[1024], le[4];
	uint64_t table;

	if (!ino)
		return logs_bad("inode 0");
	g = (ino - 1) / lv.ipg;
	if (logs_dev((uint64_t)(lv.first + 1) * lv.bs + (uint64_t)g * lv.dsize, d, lv.dsize))
		return -1;
	vol_put32(le, g);
	crc = vol_crc32c_update(vol_crc32c_update(lv.seed, le, 4), d, 0x1e);
	crc = vol_crc32c_update(vol_crc32c_update(crc, zero, 2), d + 0x20, lv.dsize - 0x20);
	if ((crc & 0xffff) != get16(d + 0x1e))
		return logs_bad("group descriptor %u's checksum does not match", g);
	table = vol_get32(d + 8) | (lv.dsize >= 64 ? (uint64_t)vol_get32(d + 0x28) << 32 : 0);
	if (table >= lv.blocks)
		return logs_bad("inode table %u is outside the filesystem", g);
	if (logs_dev(table * lv.bs + (uint64_t)((ino - 1) % lv.ipg) * lv.isize, i->raw, lv.isize))
		return -1;
	vol_put32(le, ino);
	i->seed = vol_crc32c_update(vol_crc32c_update(lv.seed, le, 4), i->raw + 0x64, 4);
	hi = lv.isize > 128 && get16(i->raw + 0x80) >= 4;
	want = get16(i->raw + 0x7c) | (hi ? get16(i->raw + 0x82) << 16 : 0);
	memset(i->raw + 0x7c, 0, 2);
	if (hi)
		memset(i->raw + 0x82, 0, 2);
	crc = vol_crc32c_update(i->seed, i->raw, lv.isize);
	if ((hi ? crc : crc & 0xffff) != want)
		return logs_bad("inode %u's checksum does not match", ino);
	i->dir = (get16(i->raw) & 0xf000) == 0x4000;
	if (!i->dir && (get16(i->raw) & 0xf000) != 0x8000)
		return logs_bad("inode %u is neither a file nor a directory", ino);
	i->flags = vol_get32(i->raw + 0x20);
	i->size = vol_get32(i->raw + 4) | (uint64_t)vol_get32(i->raw + 0x6c) << 32;
	if ((i->flags & EXT4_INLINE_FL) || !(i->flags & EXT4_EXTENTS_FL))
		return logs_bad("inode %u has no extents", ino);
	return 0;
}

/* The extent node at @p (@room bytes for entries' header and entries) into map[0..n), one device block per file block */
static int logs_extents(const struct logs_inode *i, const uint8_t *p, size_t room, int depth, uint64_t *map, uint32_t n)
{
	uint32_t entries = get16(p + 2), max = get16(p + 4);
	uint8_t *b;
	int r = 0;

	if (get16(p) != 0xf30a || entries > max || 12 + (size_t)max * 12 > room || (int)get16(p + 6) != depth)
		return logs_bad("an extent node makes no sense");
	if (!depth) {
		for (uint32_t k = 0; k < entries; k++) {
			const uint8_t *e = p + 12 + 12 * k;
			uint32_t l = vol_get32(e), len = get16(e + 4);
			uint64_t at = vol_get32(e + 8) | (uint64_t)get16(e + 6) << 32;

			/* above 32768: allocated but not written, so nothing to read */
			if (len > 32768 || l >= n)
				continue;
			len = len < n - l ? len : n - l;
			if (logs_work(len * sizeof(*map)))
				return -1;
			for (uint32_t j = 0; j < len; j++)
				map[l + j] = at + j;
		}
		return 0;
	}
	b = malloc(lv.bs);
	if (!b)
		return logs_bad("out of memory");
	for (uint32_t k = 0; k < entries && !r; k++) {
		const uint8_t *e = p + 12 + 12 * k;
		uint32_t tail;

		r = logs_block(vol_get32(e + 4) | (uint64_t)get16(e + 8) << 32, b);
		if (r)
			break;
		tail = 12 + 12 * get16(b + 4);
		if (tail > lv.bs - 4 || vol_crc32c_update(i->seed, b, tail) != vol_get32(b + tail))
			r = logs_bad("an extent block's checksum does not match");
		else
			r = logs_extents(i, b, tail, depth - 1, map, n);
	}
	free(b);
	return r;
}

/* The first @n blocks of a file or directory: where each is (0 = a hole) */
static uint64_t *logs_map(const struct logs_inode *i, uint32_t n)
{
	uint64_t *map = calloc(n ? n : 1, sizeof(*map));
	int depth = get16(i->raw + 0x28 + 6);

	if (!map) {
		logs_bad("out of memory");
		return NULL;
	}
	if (depth > 5 ? logs_bad("an extent tree %d deep", depth) :
			logs_extents(i, i->raw + 0x28, 60, depth, map, n)) {
		free(map);
		return NULL;
	}
	return map;
}

/* Each entry of directory @i to @fn (0 = go on), names cut to 255 */
static int logs_dir(const struct logs_inode *i, int (*fn)(void *, const char *, uint32_t), void *arg)
{
	uint32_t n = i->size / lv.bs;
	uint64_t *map;
	uint8_t *b;
	int r = 0;

	if (!i->dir || i->size > LOGS_DIR_MAX)
		return logs_bad("not a directory of a sensible size");
	map = logs_map(i, n);
	b = malloc(lv.bs);
	if (!map || !b) {
		free(map);
		free(b);
		return map ? logs_bad("out of memory") : -1;
	}
	for (uint32_t k = 0; k < n && !r; k++) {
		const uint8_t *t = b + lv.bs - 12;

		r = map[k] ? logs_block(map[k], b) : logs_bad("a hole in a directory");
		if (r)
			break;
		if (vol_get32(t) || get16(t + 4) != 12 || t[6] || t[7] != 0xde ||
		    vol_crc32c_update(i->seed, b, lv.bs - 12) != vol_get32(t + 8)) {
			/* an index block of a large directory holds no entries but . and .. */
			if ((i->flags & EXT4_INDEX_FL) && (!k || (!vol_get32(b) && get16(b + 4) == lv.bs)))
				continue;
			r = logs_bad("a directory block's checksum does not match");
			break;
		}
		for (uint32_t o = 0; o < lv.bs - 12 && !r;) {
			uint32_t len = get16(b + o + 4), nl = b[o + 6];
			char name[256];

			if (len < 8 || len % 4 || len > lv.bs - 12 - o || nl + 8 > len) {
				r = logs_bad("a directory entry makes no sense");
				break;
			}
			memcpy(name, b + o + 8, nl);
			name[nl] = 0;
			if (vol_get32(b + o))
				r = fn(arg, name, vol_get32(b + o));
			o += len;
		}
	}
	free(map);
	free(b);
	return r;
}

struct logs_find {
	const char *name;
	uint32_t ino;
};

static int logs_find(void *arg, const char *name, uint32_t ino)
{
	struct logs_find *f = arg;

	if (!strcmp(name, f->name))
		f->ino = ino;
	return 0;
}

struct logs_list {
	char name[64][LOGS_NAME];
	uint32_t ino[64];
	unsigned int n, max;
	int sessions;		/* names of sessions, else of files */
};

static int logs_session_name(const char *n)
{
	for (int i = 0; i < 15; i++)
		if (i == 6 ? n[i] != '-' : !(n[i] >= '0' && n[i] <= '9') && !(i > 6 && n[i] >= 'a' && n[i] <= 'f'))
			return 0;
	return !n[15];
}

static int logs_file_name(const char *n)
{
	size_t l = strspn(n, "abcdefghijklmnopqrstuvwxyz0123456789.-_");

	return l && l < LOGS_NAME && !n[l] && n[0] != '.';
}

static int logs_add(void *arg, const char *name, uint32_t ino)
{
	struct logs_list *l = arg;
	unsigned int k;

	if (l->n == l->max || !(l->sessions ? logs_session_name(name) : logs_file_name(name)))
		return 0;
	/* sorted; sessions the newest (the highest number) first */
	for (k = l->n; k && (strcmp(l->name[k - 1], name) > 0) != l->sessions; k--) {
		strcpy(l->name[k], l->name[k - 1]);
		l->ino[k] = l->ino[k - 1];
	}
	snprintf(l->name[k], LOGS_NAME, "%s", name);
	l->ino[k] = ino;
	l->n++;
	return 0;
}

struct logs_out {
	char *p;
	size_t n, max;
};

/* Text as section lines; 0, or -1 if it does not fit */
static int logs_put(struct logs_out *o, const uint8_t *p, size_t n, int *bol)
{
	for (size_t i = 0; i < n; i++) {
		if (o->max - o->n < 2)
			return -1;
		if (!p[i])
			continue;
		if (*bol)
			o->p[o->n++] = '|';
		*bol = p[i] == '\n';
		/* a bare CR would end a line for the app's reader */
		o->p[o->n++] = p[i] == '\r' ? ' ' : p[i];
	}
	return 0;
}

struct logs_blk {
	uint64_t no;
	const uint8_t *b;
};

static int logs_by_no(const void *a, const void *b)
{
	const struct logs_blk *x = a, *y = b;

	return x->no < y->no ? -1 : x->no > y->no;
}

static int logs_blk_ok(const uint8_t *b, const char *session, const char *file, uint32_t slot, uint64_t *no)
{
	uint32_t head = vol_get32(b + 72), ring = vol_get32(b + 76), crc;
	static const uint8_t zero[4];

	if (memcmp(b, "OQVRLOG1", 8) || vol_get32(b + 12) > LOGS_TEXT || strncmp((char *)b + 24, session, LOGS_NAME) ||
	    strncmp((char *)b + 48, file, LOGS_NAME) || !head || !ring || head > LOGS_FILE_BLOCKS ||
	    ring > LOGS_FILE_BLOCKS)
		return 0;
	*no = vol_get64(b + 16);
	if ((*no < head ? *no : head + (*no - head) % ring) != slot)
		return 0;
	crc = vol_crc32c_update(vol_crc32c_update(~0u, b, 8), zero, 4);
	return ~vol_crc32c_update(crc, b + 12, VOL_BLOCK - 12) == vol_get32(b + 8);
}

/*
 * One file's text: its blocks in order, whole lines only. Where blocks are missing (written over by later ones, or
 * lost in an unclean end) a line says how many. 0 = in @o, 1 = does not fit, -1 = the filesystem cannot be trusted.
 */
static int logs_file(uint32_t ino, const char *session, const char *file, struct logs_out *o)
{
	uint32_t n, per = VOL_BLOCK / lv.bs, k = 0;
	struct logs_blk *v = NULL;
	struct logs_inode i;
	uint64_t *map = NULL;
	uint8_t *d = NULL;
	char l[96];
	int rc = -1, bol = 1;

	if (logs_inode(ino, &i))
		return -1;
	if (i.dir)
		return 0;
	n = i.size / VOL_BLOCK < LOGS_FILE_BLOCKS ? i.size / VOL_BLOCK : LOGS_FILE_BLOCKS;
	map = logs_map(&i, n * per);
	if (!map)
		return -1;
	d = calloc(n ? n : 1, VOL_BLOCK);
	v = calloc(n ? n : 1, sizeof(*v));
	if (!d || !v) {
		logs_bad("out of memory");
		goto out;
	}
	for (uint32_t s = 0; s < n; s++) {
		uint8_t *b = d + (size_t)s * VOL_BLOCK;

		/* a hole reads as zeros */
		for (uint32_t j = 0; j < per; j++)
			if (map[s * per + j] && logs_block(map[s * per + j], b + j * lv.bs))
				goto out;
		if (logs_blk_ok(b, session, file, s, &v[k].no))
			v[k++].b = b;
	}
	qsort(v, k, sizeof(*v), logs_by_no);
	rc = 1;
	for (uint32_t a = 0, e; a < k; a = e) {
		uint64_t missing = v[a].no - (a ? v[a - 1].no + 1 : 0);
		uint32_t from = 0, to, last;
		const uint8_t *p;

		for (e = a + 1; e < k && v[e].no == v[e - 1].no + 1; e++)
			;
		if (missing) {
			snprintf(l, sizeof(l), "[oqvr-volume: %llu KiB of the log not kept]\n",
				 (unsigned long long)missing * VOL_BLOCK >> 10);
			if (logs_put(o, (uint8_t *)l, strlen(l), &bol))
				goto out;
			/* into the run at its first line start */
			for (; a < e; a++, from = 0) {
				p = memchr(v[a].b + LOGS_HDR, '\n', vol_get32(v[a].b + 12));
				if (p) {
					from = p + 1 - (v[a].b + LOGS_HDR);
					break;
				}
			}
		}
		/* and out of it after its last line's end */
		for (last = e, to = 0; last > a; last--) {
			p = memrchr(v[last - 1].b + LOGS_HDR, '\n', vol_get32(v[last - 1].b + 12));
			if (p) {
				to = p + 1 - (v[last - 1].b + LOGS_HDR);
				break;
			}
		}
		for (uint32_t x = a; x < last; x++, from = 0) {
			uint32_t end = x + 1 == last ? to : vol_get32(v[x].b + 12);

			if (end > from && logs_put(o, v[x].b + LOGS_HDR + from, end - from, &bol))
				goto out;
		}
	}
	rc = 0;
out:
	free(map);
	free(d);
	free(v);
	return rc;
}

/* Session @s (the @nth newest) whole into @o: 0, 1 = does not fit, -1 */
static int logs_session(uint32_t ino, const char *s, unsigned int nth, struct logs_out *o)
{
	struct logs_list f = {.max = LOGS_FILES};
	struct logs_inode i;
	int r;

	if (logs_inode(ino, &i) || logs_dir(&i, logs_add, &f))
		return -1;
	for (unsigned int k = 0; k < f.n; k++) {
		/* room for the three marker lines */
		if (o->max - o->n < 256)
			return 1;
		o->n += sprintf(o->p + o->n, "OQVR_REPORT_BEGIN log%u-%s\n", nth, f.name[k]);
		o->max -= 128;
		r = logs_file(f.ino[k], s, f.name[k], o);
		o->max += 128;
		if (r)
			return r;
		o->n += sprintf(o->p + o->n, "OQVR_REPORT_END log%u-%s\n", nth, f.name[k]);
	}
	return 0;
}

static int logs_read(void)
{
	static const char *const path[] = LOGS_PATH;
	struct logs_list l = {.max = 64, .sessions = 1};
	struct logs_out o = {.max = LOGS_OUT_MAX};
	unsigned int given = 0;
	struct logs_inode i;
	uint32_t ino = 2;
	int unclean = 0, r;

	if (logs_super(&unclean))
		return stop("logs: %s", lv.why);
	if (unclean)
		say("info", "logs: Linux did not close the volume; the last minutes may be missing");
	for (size_t k = 0; k < sizeof(path) / sizeof(path[0]); k++) {
		struct logs_find f = {.name = path[k]};

		if (logs_inode(ino, &i) || logs_dir(&i, logs_find, &f))
			return stop("logs: %s: %s", path[k], lv.why);
		if (!f.ino) {
			say("ok", "logs: none on the volume");
			return 0;
		}
		ino = f.ino;
	}
	if (logs_inode(ino, &i) || logs_dir(&i, logs_add, &l))
		return stop("logs: %s", lv.why);
	o.p = malloc(o.max);
	if (!o.p)
		return stop("out of memory");
	for (unsigned int k = 0; k < l.n && k < LOGS_SESSIONS; k++) {
		size_t was = o.n;

		lv.why[0] = 0;
		r = logs_session(l.ino[k], l.name[k], k + 1, &o);
		if (r) {
			o.n = was;
			say("info", "logs: session %s (log%u) left out: %s", l.name[k], k + 1,
			    r > 0 ? "no room for it in the report" : lv.why);
			continue;
		}
		given++;
		say("info", "logs: log%u is session %s", k + 1, l.name[k]);
	}
	fwrite(o.p, 1, o.n, stdout);
	free(o.p);
	say("ok", "logs: %u of %u sessions", given, l.n);
	return 0;
}

static int logs(void)
{
	uint8_t c[VOL_BLOCK];
	struct stat st;
	int r;

	lv.fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (lv.fd < 0)
		return errno == ENOENT ? stop("no volume") : stop("open: %s", strerror(errno));
	if (fstat(lv.fd, &st) || !S_ISREG(st.st_mode)) {
		r = stop("not a regular file");
	} else if ((uint64_t)st.st_size < VOL_MIN_BYTES || (uint64_t)st.st_size > VOL_MAX_BYTES ||
		   st.st_size % VOL_GROUP_BYTES) {
		r = stop("size %llu bytes: a volume is %llu to %llu in steps of %llu", (unsigned long long)st.st_size,
			 (unsigned long long)VOL_MIN_BYTES, (unsigned long long)VOL_MAX_BYTES,
			 (unsigned long long)VOL_GROUP_BYTES);
	} else {
		r = policy(lv.fd, VOL_PATH);
	}
	if (!r) {
		lv.n_groups = st.st_size / VOL_GROUP_BYTES;
		lv.bytes = lv.n_groups * (VOL_GROUP_BLOCKS - 2) * VOL_BLOCK;
		lv.seen = calloc(1, lv.n_groups / 8 + 1);
		if (!lv.seen || read_full(lv.fd, c, VOL_BLOCK, 0)) {
			r = stop("logs: the first block could not be read");
		} else {
			/* every other canary must carry the first one's nonce; the first is checked with its group */
			memcpy(lv.nonce, c + 32, 16);
			r = logs_read();
		}
		free(lv.seen);
	}
	close(lv.fd);
	return r;
}

#endif
