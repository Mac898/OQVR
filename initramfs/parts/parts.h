/* SPDX-License-Identifier: GPL-3.0-or-later */
/* oqvr-parts: what its files share. The program is described in main.c. */
#ifndef OQVR_PARTS_H
#define OQVR_PARTS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BLOCK	4096u
#define MIB	(1u << 20)
#define ERR_MAX	200

/* Every function that can fail returns false (or NULL) and leaves why in err. */
extern char err[ERR_MAX];
bool no(const char *fmt, ...) __attribute__((format(printf, 1, 2)));	/* sets err; always false */
void note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));	/* one line `note TEXT` */
void *xalloc(size_t n);							/* zeroed; ends the program without memory */

/* ---- dev.c: partitions by name, opened for reading only ---- */
struct dev {
	int fd;
	uint64_t size;
	char name[37], node[16];	/* the partition's name, sda2 */
};

bool dev_open(struct dev *d, const char *part);		/* a partition by its name */
bool dev_open_disk(struct dev *d, const char *part);	/* the whole disk that has that partition */
bool dev_read(const struct dev *d, uint64_t at, void *buf, size_t n);
void dev_close(struct dev *d);
bool slot_find(char slot[3]);				/* _a or _b */

/* ---- super.c: a logical partition, or a plain one, as one run of bytes ---- */
struct run {
	uint64_t at, len, from;		/* bytes; from: in the device, NOWHERE for zeros */
};
#define NOWHERE UINT64_MAX

struct vol {
	const struct dev *dev;
	struct run *runs;
	uint32_t n_runs;
	uint64_t size;
	struct tree *tree;		/* its hash tree, or NULL: unchecked */
};

void vol_plain(struct vol *v, const struct dev *d);
bool vol_logical(struct vol *v, const struct dev *super, const char *name, int slot);
bool vol_tree(struct vol *v, bool *has);	/* from now on every block read is checked; *has false: there is none */
bool vol_read(struct vol *v, uint64_t at, void *buf, size_t n);
void vol_free(struct vol *v);

/* ---- ext4.c, fat.c: files of a filesystem that is never mounted ---- */
struct fs {
	struct vol *v;
	bool fat;
	/* ext4 */
	uint32_t bs, inode_size, inodes_per_group, desc_size, first_block;
	uint64_t blocks, inodes;
	struct moved *moved;		/* blocks whose newest contents are in the journal, by number */
	uint32_t n_moved;
	/* FAT */
	uint32_t cluster, clusters, bits, root_cluster, root_len;
	uint64_t root_at, data_at;
	uint8_t *table;
	uint32_t table_len;
};

typedef void (*name_fn)(const char *name, void *arg);

bool ext4_open(struct fs *f, struct vol *v);
bool fat_open(struct fs *f, struct vol *v);
void fs_close(struct fs *f);
/* A regular file, whole, at most max bytes; NULL and err if there is none. FAT names are compared without case. */
uint8_t *fs_file(struct fs *f, const char *path, size_t max, size_t *n);
/* Every name in a directory (FAT: in lower case) */
bool fs_names(struct fs *f, const char *path, name_fn fn, void *arg);
uint8_t *ext4_file(struct fs *f, const char *path, size_t max, size_t *n);
bool ext4_names(struct fs *f, const char *path, name_fn fn, void *arg);
uint8_t *fat_file(struct fs *f, const char *path, size_t max, size_t *n);
bool fat_names(struct fs *f, const char *path, name_fn fn, void *arg);

/* ---- hash.c ---- */
void sha1(const void *a, size_t na, const void *b, size_t nb, uint8_t out[20]);		/* of a, then b */
void sha256(const void *a, size_t na, const void *b, size_t nb, uint8_t out[32]);
uint32_t crc32c(uint32_t crc, const void *p, size_t n);		/* Castagnoli, not inverted at either end */
uint32_t crc32(const void *p, size_t n);

/* ---- system.c: a system image in a partition of ours ---- */
bool system_show(const char *part);

static inline uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static inline uint32_t le32(const uint8_t *p) { return le16(p) | (uint32_t)le16(p + 2) << 16; }
static inline uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }
static inline uint16_t be16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static inline uint32_t be32(const uint8_t *p) { return (uint32_t)be16(p) << 16 | be16(p + 2); }
static inline uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
#endif
