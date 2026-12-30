// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The storage's partitions by name. This is the only file that opens one, at one place (node_open), for reading only:
 * the kernel then refuses every write through the descriptor, whatever the rest of the program does. Nothing is mounted
 * and no ioctl but BLKROGET is used. A disk or partition that does not already read as read-only is not opened.
 */
#define _GNU_SOURCE
#include "parts.h"
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

extern const char *root;	/* "" on the headset; the test's directory */

static bool read_text(const char *path, char *buf, size_t n)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t r = fd < 0 ? -1 : read(fd, buf, n - 1);

	if (fd >= 0)
		close(fd);
	buf[r > 0 ? r : 0] = 0;
	return r > 0;
}

static bool node_open(struct dev *d, const char *node, const char *sys)
{
	char path[512], ro[8];
	struct stat st;
	int on = 0;
	off_t end;

	snprintf(path, sizeof(path), "%s/ro", sys);
	if (!read_text(path, ro, sizeof(ro)) || ro[0] != '1' || ro[1] != '\n')
		return no("%s is not read-only", node);
	snprintf(path, sizeof(path), "%s/dev/%s", root, node);
	d->fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (d->fd < 0)
		return no("%s cannot be opened: %s", node, strerror(errno));
	/* A test's image is a plain file; on the headset only a block device will do */
	if (fstat(d->fd, &st) || !(*root ? S_ISREG(st.st_mode) : S_ISBLK(st.st_mode)) ||
	    (!*root && (ioctl(d->fd, BLKROGET, &on) || !on)) || (end = lseek(d->fd, 0, SEEK_END)) <= 0) {
		dev_close(d);
		return no("%s is not a read-only block device with a size", node);
	}
	d->size = (uint64_t)end;
	snprintf(d->node, sizeof(d->node), "%s", node);
	return true;
}

/* The one partition whose name is PART: its directory in sysfs, .../sda/sda2 */
static bool part_find(const char *part, char *sys, size_t n)
{
	char pat[512], text[512], want[64];
	glob_t g;
	int hits = 0;

	snprintf(pat, sizeof(pat), "%s/sys/block/sd*/sd*/uevent", root);
	snprintf(want, sizeof(want), "PARTNAME=%s\n", part);
	if (!glob(pat, 0, NULL, &g)) {
		for (size_t i = 0; i < g.gl_pathc; i++) {
			const char *at;

			if (!read_text(g.gl_pathv[i], text, sizeof(text)) || !(at = strstr(text, want)) ||
			    (at != text && at[-1] != '\n'))
				continue;
			hits++;
			snprintf(sys, n, "%.*s", (int)(strlen(g.gl_pathv[i]) - strlen("/uevent")), g.gl_pathv[i]);
		}
		globfree(&g);
	}
	if (!hits)
		return no("there is no partition %s", part);
	return hits == 1 || no("%d partitions are called %s", hits, part);
}

bool dev_open(struct dev *d, const char *part)
{
	char sys[512];

	*d = (struct dev){ .fd = -1 };
	snprintf(d->name, sizeof(d->name), "%s", part);
	return part_find(part, sys, sizeof(sys)) && node_open(d, strrchr(sys, '/') + 1, sys);
}

bool dev_open_disk(struct dev *d, const char *part)
{
	char sys[512];

	*d = (struct dev){ .fd = -1 };
	if (!part_find(part, sys, sizeof(sys)))
		return false;
	*strrchr(sys, '/') = 0;
	snprintf(d->name, sizeof(d->name), "disk");
	return node_open(d, strrchr(sys, '/') + 1, sys);
}

bool dev_read(const struct dev *d, uint64_t at, void *buf, size_t n)
{
	uint8_t *p = buf;

	if (at > d->size || n > d->size - at)
		return no("%s ends before byte %llu", d->name, (unsigned long long)at + n);
	while (n) {
		ssize_t r = pread(d->fd, p, n, (off_t)at);

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return no("%s cannot be read at byte %llu: %s", d->name, (unsigned long long)at,
				  r ? strerror(errno) : "it ends");
		p += r;
		at += r;
		n -= r;
	}
	return true;
}

void dev_close(struct dev *d)
{
	if (d->fd >= 0)
		close(d->fd);
	d->fd = -1;
}

/*
 * The slot in use: the bootloader's word on the command line, where Linux was started by it. After a launch by the app
 * there is none; then the bootloader's mark in the partition table, the active bit of xros_a or xros_b.
 */
#define ACTIVE_BIT 50

bool slot_find(char slot[3])
{
	static const char word[] = "androidboot.slot_suffix=";
	char path[512], line[4096];
	uint8_t head[BLOCK], *table;
	struct dev d;
	int active = 0;
	uint32_t n, size;
	const char *at;

	snprintf(path, sizeof(path), "%s/proc/cmdline", root);
	at = read_text(path, line, sizeof(line)) ? strstr(line, word) : NULL;
	if (at && (at == line || at[-1] == ' ')) {
		at += sizeof(word) - 1;
		if (at[0] != '_' || (at[1] != 'a' && at[1] != 'b') || !strchr(" \n", at[2]))
			return no("the command line names no slot that there is");
		memcpy(slot, at, 2);
		slot[2] = 0;
		note("slot %s, from the bootloader", slot);
		return true;
	}
	if (!dev_open_disk(&d, "xros_a"))
		return false;
	if (!dev_read(&d, BLOCK, head, BLOCK)) {
		dev_close(&d);
		return false;
	}
	n = le32(head + 80);
	size = le32(head + 84);
	if (memcmp(head, "EFI PART", 8) || size != 128 || !n || n > 128 || le64(head + 72) >= d.size / BLOCK) {
		dev_close(&d);
		return no("the partition table has another shape");
	}
	table = xalloc(n * size);
	if (!dev_read(&d, le64(head + 72) * BLOCK, table, n * size) || crc32(table, n * size) != le32(head + 88)) {
		free(table);
		dev_close(&d);
		return no("the partition table is damaged");
	}
	dev_close(&d);
	for (uint32_t i = 0; i < n; i++) {
		static const char name[] = "xros_";
		const uint8_t *e = table + i * size, *w = e + 56;
		int k = 0;

		while (k < 5 && le16(w + 2 * k) == name[k])
			k++;
		if (k == 5 && !le16(w + 14) && (le16(w + 10) == 'a' || le16(w + 10) == 'b') && !le16(w + 12) &&
		    le64(e + 48) >> ACTIVE_BIT & 1)
			active |= le16(w + 10) == 'a' ? 1 : 2;
	}
	free(table);
	if (active != 1 && active != 2)
		return no("the partition table marks %s slot as active", active ? "more than one" : "no");
	snprintf(slot, 3, "_%c", active == 1 ? 'a' : 'b');
	note("slot %s, from the partition table", slot);
	return true;
}
