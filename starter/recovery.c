// SPDX-License-Identifier: GPL-3.0-or-later
// A request of Android's own (a factory reset, a rescue) goes to Android's own recovery. The image was made from the headset's
// `recovery` and still carries that image's ramdisk: it takes the place of ours in RAM, unpacked with the calls the kernel makes
// (init/initramfs.c), and its /init goes on as pid 1, with the arguments the kernel gave us.
//
// Android's first stage mounts /proc and /sys itself and gives up when they are there already. So this happens before the
// starter has opened, mounted or loaded anything else.
#include "starter.h"
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <linux/magic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define CPIO "/lib/starter/recovery.cpio"
#define HEAD 110

struct entry {
	uint32_t ino, mode, uid, gid, nlink, mtime, size, dev[2], rdev[2];
	const char *name;       // without a leading / or ./
	uint8_t *data;
};

static uint32_t hex8(const uint8_t *p)
{
	char s[9] = "";

	memcpy(s, p, 8);
	return strtoul(s, NULL, 16);
}

// The entry at *AT, which moves on. 1: an entry, 0: the end, -1: damaged.
static int next(const struct buf *b, size_t *at, struct entry *e)
{
	uint32_t f[13], len;
	const uint8_t *h;
	size_t data;

again:
	while (*at < b->n && !b->p[*at])        // archives may follow each other, with zeros between them
		++*at;
	if (*at == b->n)
		return 0;
	h = b->p + *at;
	if (b->n - *at < HEAD || memcmp(h, "070701", 6) || strspn((char *)h + 6, "0123456789abcdefABCDEF") < HEAD - 6)
		return -1;
	for (int i = 0; i < 13; i++)
		f[i] = hex8(h + 6 + 8 * i);
	len = f[11];
	data = *at + ((HEAD + (size_t)len + 3) & ~(size_t)3);
	if (!len || len > 4096 || data > b->n || f[6] > b->n - data || h[HEAD + len - 1])
		return -1;
	*e = (struct entry){ f[0], f[1], f[2], f[3], f[4], f[5], f[6], { f[7], f[8] }, { f[9], f[10] },
			     (const char *)h + HEAD, b->p + data };
	*at = data + (((size_t)f[6] + 3) & ~(size_t)3);
	if (*at > b->n)
		*at = b->n;
	if (!strcmp(e->name, "TRAILER!!!"))
		goto again;
	while (*e->name == '/' || !strncmp(e->name, "./", 2))
		e->name++;
	return 1;
}

static bool climbs(const char *s)
{
	for (; s; s = strchr(s, '/'), s = s ? s + 1 : NULL)
		if (!strncmp(s, "..", 2) && (!s[2] || s[2] == '/'))
			return true;
	return false;
}

static const char *valid(const struct buf *b)
{
	struct entry e;
	bool init = false, recovery = false;
	size_t at = 0;
	int r;

	while ((r = next(b, &at, &e)) > 0) {
		if (climbs(e.name))
			return "Android's recovery is damaged";
		init |= !strcmp(e.name, "init");
		recovery |= !strcmp(e.name, "system/bin/recovery");
	}
	return r < 0 ? "Android's recovery is damaged" : init && recovery ? NULL : "Android's recovery is not whole";
}

static void stamp(const char *path, uint32_t mtime)
{
	struct timespec t[2] = { { .tv_sec = mtime }, { .tv_sec = mtime } };

	utimensat(AT_FDCWD, path, t, AT_SYMLINK_NOFOLLOW);
}

// An earlier name of the same file, for a hard link.
static const char *earlier(const struct buf *b, size_t before, const struct entry *want, char *out, size_t n)
{
	struct entry e;
	size_t at = 0;

	while (at < before && next(b, &at, &e) > 0)
		if (e.ino == want->ino && e.dev[0] == want->dev[0] && e.dev[1] == want->dev[1] &&
		    (e.mode & S_IFMT) == (want->mode & S_IFMT) && e.nlink >= 2) {
			snprintf(out, n, "/%s", e.name);
			return out;
		}
	return NULL;
}

static bool make(const struct buf *b, size_t after, const struct entry *e)
{
	char path[4100], old[4100], to[4100];
	bool linked = false, ok = true;

	snprintf(path, sizeof path, "/%s", e->name);
	if (!S_ISDIR(e->mode) && !S_ISLNK(e->mode) && e->nlink >= 2 && earlier(b, after, e, old, sizeof old))
		if (!(linked = !link(old, path)))
			return false;
	if (S_ISREG(e->mode)) {
		int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC | (linked ? 0 : O_TRUNC), e->mode & 07777);
		size_t done = 0;
		ssize_t r = 1;

		if (fd < 0)
			return false;
		ok = !fchown(fd, e->uid, e->gid) && !fchmod(fd, e->mode & 07777);
		while (done < e->size && (r = write(fd, e->data + done, e->size - done)) > 0)
			done += r;
		close(fd);
		ok = ok && done == e->size;
	} else if (S_ISDIR(e->mode)) {
		if (mkdir(path, e->mode & 07777) && errno != EEXIST)
			return false;
		ok = !chown(path, e->uid, e->gid) && !chmod(path, e->mode & 07777);
	} else if (S_ISLNK(e->mode)) {
		if (e->size >= sizeof to)
			return false;
		snprintf(to, sizeof to, "%.*s", (int)e->size, (char *)e->data);
		ok = !symlink(to, path) && !lchown(path, e->uid, e->gid);
	} else if (!linked) {
		ok = !mknod(path, e->mode, makedev(e->rdev[0], e->rdev[1])) && !chown(path, e->uid, e->gid) &&
		     !chmod(path, e->mode & 07777);
	}
	stamp(path, e->mtime);
	return ok;
}

// All but what every kernel unpacks from itself before the ramdisk.
static int drop(const char *path, const struct stat *st, int type, struct FTW *f)
{
	(void)st;
	if (f->level && strcmp(path, "/dev") && strcmp(path, "/dev/console") && strcmp(path, "/root"))
		return type == FTW_DP ? rmdir(path) : unlink(path);
	return 0;
}

// Returns only with a reason, and with nothing changed: once the root is touched it is Android's recovery or power off.
const char *recovery_start(char **argv, char **envp)
{
	struct buf b;
	struct entry e;
	struct statfs fs;
	struct stat root, sub;
	const char *why;
	size_t at = 0, was = 0;

	if (!read_all(P(CPIO), 512 << 20, &b))
		return "this image has no recovery of Android's";
	if ((why = valid(&b))) {
		free(b.p);
		return why;
	}
#ifdef STARTER_TEST
	if (getenv("STARTER_ROOT")) {
		printf("END recovery: %s\n", argv[0]);
		exit(0);
	}
#endif
	// what follows deletes the whole root: only as pid 1, only in RAM, only with nothing mounted below
	if (getpid() != 1 || statfs("/", &fs) || (fs.f_type != (long)TMPFS_MAGIC && fs.f_type != (long)RAMFS_MAGIC) ||
	    stat("/", &root) || (!stat("/proc", &sub) && sub.st_dev != root.st_dev) ||
	    (!stat("/sys", &sub) && sub.st_dev != root.st_dev)) {
		free(b.p);
		return "the root is not free for Android's recovery";
	}
	say("Android's own recovery takes over");
	if (nftw("/", drop, 32, FTW_DEPTH | FTW_PHYS | FTW_MOUNT))
		power_off("the root could not be emptied");
	for (; next(&b, &at, &e) > 0; was = at)
		if (!make(&b, was, &e))
			power_off("Android's recovery could not be unpacked");
	for (at = 0; next(&b, &at, &e) > 0; )   // a folder's time last: each file made in it changes it
		if (S_ISDIR(e.mode)) {
			char path[4100];

			snprintf(path, sizeof path, "/%s", e.name);
			stamp(path, e.mtime);
		}
	if (!chdir("/"))
		execve("/init", argv, envp);
	power_off("Android's recovery did not start");
	return NULL;
}
