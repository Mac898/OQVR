// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-volume: the app's read-write volume for Linux, run as root through su.
 *
 *   oqvr-volume create MIB   make the volume: MIB (a multiple of 2, 64 to 32768) MiB
 *   oqvr-volume create MIB follow
 *                            create for an app that shows its progress: one such create at a time (a lock on VOL_DIR
 *                            that ends with the process, so a leftover is told from a create still running), and the
 *                            facts `groups N` and `written N` every FOLLOW_GROUPS groups
 *   oqvr-volume check        pin it again, check its extents and every canary (also after a return)
 *   oqvr-volume delete       remove the volume (only a file that carries its first canary) and any
 *                            unfinished create
 *   oqvr-volume probe        read only: whether the volume's place takes a volume (the encryption policy and
 *                            SELinux label of VOL_PARENT and of VOL_DIR if it is there, the free space, whether a
 *                            volume or an unfinished create is there: facts `volume none|there` and, when there,
 *                            `volume_size BYTES`, which the app reads before it offers a create); writes nothing
 *   oqvr-volume state        probe, then its numbers as facts: `free`, `keep` (what a create leaves free) and
 *                            `reclaim` (what an unfinished create holds, which the next create frees first), all
 *                            bytes, and `unfinished none|leftover|running` (running: its create holds the lock);
 *                            writes nothing
 *   oqvr-volume addon-import copy the read-only add-on image the user pushed (ADDON_SRC, with its sha256 in
 *                            ADDON_SRC_SHA) into ADDON_PATH, then addon-check; the pushed files are removed after
 *   oqvr-volume addon-check  read only: the add-on image's policy, shape, extents and sha256 (the launch's facts)
 *   oqvr-volume addon-delete remove the add-on image (only a squashfs) and any unfinished import
 *   oqvr-volume logs         read only: the logs of the last sessions, which Linux keeps on the volume, as report
 *                            sections (logs.h)
 *
 * The add-on image (addon.h) is a squashfs of programs the user supplies (such as SteamVR), at most 2 GiB, that the
 * loader maps read-only beside the APK and Linux mounts read-only. It lives in VOL_DIR beside the volume, for the
 * same reason: the loader hands Linux only that directory's key. addon-import makes VOL_DIR as create does (the
 * parent's and the directory's policy checked first), refuses unless the source is a regular file that starts with
 * the squashfs magic and matches its sha256 file, keeps the same free space as create, writes the copy under a
 * temporary name (0600, O_EXCL, fallocate'd first so f2fs gives it long extents), fsyncs and renames it (never over
 * an existing image), and checks it. Linux never writes it.
 *
 * The volume is one file at VOL_PATH, in a directory of its own under a persistent Android directory that carries
 * the system device-encrypted policy (the key the loader hands to Linux). create makes that directory (0700) and the
 * file under a temporary name (0600, O_EXCL; a leftover of an interrupted create is removed first), pins it with
 * F2FS_IOC_SET_PIN_FILE before fallocate (so f2fs gives it whole segments and never moves them), allocates it,
 * writes every block (a canary in the first and last block of each 2 MiB group, zeros elsewhere; volume.h), fsyncs
 * it, renames it to VOL_PATH (never over an existing volume), then runs check. A failed create removes the file.
 * Before any of that it refuses unless userdata keeps the larger of 4 GiB and a tenth of its size free afterwards
 * (stop line `not enough free space: ...`).
 *
 * create (before it writes anything: VOL_PARENT, whose policy a new directory inherits, then VOL_DIR), check (the
 * file) and probe read the encryption policy and stop unless it is /data/app's (volume.h, vol_policy_check): the
 * loader leaves a volume with another policy out. They also log the SELinux labels of what they read.
 *
 * check: F2FS_IOC_SET_PIN_FILE(1) again (it returns the pin's GC-failure count). Pinning again keeps that count,
 * and the loader leaves a volume out once it reaches an eighth of f2fs's threshold, so a count above zero is reset
 * by unpinning and pinning again (f2fs may move blocks in between; the checks below run after). Then FS_IOC_FIEMAP
 * (synced) for the extent rules of vol_extents_check, the file's cached pages dropped, and every canary read back
 * through the filesystem with one nonce.
 *
 * Output, for the app: `OQVR_VOLUME info|ok|stop TEXT`, `OQVR_VOLUME_FACT KEY VALUE` and last `OQVR_VOLUME_END RC`.
 * The facts after a passing check are what the launch gives the loader: ino, size, nonce, pin_failures, extents.
 *
 * What it writes: only VOL_DIR and the files in it (the volume, the add-on image), and addon-import removes the two
 * files the user pushed under /data/local/tmp. Never a block device, a partition or any other path.
 *
 * Test mode: with OQVR_TEST_ROOT (a directory holding the file OQVR_TEST_ROOT) the volume lives under it, root is
 * not needed, the encryption policy is not read and the f2fs pin ioctl is skipped (a host test runs on any
 * filesystem); FIEMAP rules are reported as info there, since only f2fs allocates pinned segments.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/xattr.h>
#include <unistd.h>

#include "addon.h"
#include "volume.h"

#define VOL_PARENT	"/data/misc"
#define VOL_DIR		VOL_PARENT "/oqvr"
#define VOL_PATH	VOL_DIR "/rw-volume.img"
#define VOL_TMP		VOL_DIR "/rw-volume.new"
#define ADDON_PATH	VOL_DIR "/addon.sqfs"
#define ADDON_TMP	VOL_DIR "/addon.new"
#define ADDON_SRC	"/data/local/tmp/oqvr-addon.sqfs"
#define ADDON_SRC_SHA	ADDON_SRC ".sha256"
#ifndef F2FS_IOC_SET_PIN_FILE
#define F2FS_IOC_SET_PIN_FILE	_IOW(0xf5, 13, uint32_t)
#endif
#define FIEMAP_CHUNK	4096u	/* extents asked for at once */
#define CANARY_BATCH	32u	/* groups whose canaries are read ahead together: 64 reads for the storage's queue */
#define FOLLOW_GROUPS	64u	/* 128 MiB between two progress facts */

static char parent[512], dir[512], path[512], tmp[512];
static char a_path[512], a_tmp[512], a_src[512], a_src_sha[512];
static int test_mode;

static void say(const char *kind, const char *fmt, ...)
{
	va_list ap;

	printf("OQVR_VOLUME %s ", kind);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

static int end(int rc)
{
	printf("OQVR_VOLUME_END %d\n", rc);
	return rc;
}

static int stop(const char *fmt, ...)
{
	va_list ap;

	printf("OQVR_VOLUME stop ");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	return 1;
}

static int setup_paths(void)
{
	const char *root = getenv("OQVR_TEST_ROOT");
	char marker[600];
	struct stat st;

	if (root && *root) {
		if (root[0] != '/' || strlen(root) > 400)
			return stop("bad OQVR_TEST_ROOT");
		snprintf(marker, sizeof(marker), "%s/OQVR_TEST_ROOT", root);
		if (stat(marker, &st) || !S_ISREG(st.st_mode))
			return stop("OQVR_TEST_ROOT has no marker file");
		test_mode = 1;
	} else {
		root = "";
		if (geteuid() != 0)
			return stop("not root");
	}
	snprintf(parent, sizeof(parent), "%s%s", root, VOL_PARENT);
	snprintf(dir, sizeof(dir), "%s%s", root, VOL_DIR);
	snprintf(path, sizeof(path), "%s%s", root, VOL_PATH);
	snprintf(tmp, sizeof(tmp), "%s%s", root, VOL_TMP);
	snprintf(a_path, sizeof(a_path), "%s%s", root, ADDON_PATH);
	snprintf(a_tmp, sizeof(a_tmp), "%s%s", root, ADDON_TMP);
	snprintf(a_src, sizeof(a_src), "%s%s", root, ADDON_SRC);
	snprintf(a_src_sha, sizeof(a_src_sha), "%s%s", root, ADDON_SRC_SHA);
	return 0;
}

_Static_assert(sizeof(struct vol_policy) == 12, "struct vol_policy is the kernel's fscrypt v1 policy");

/* @fd's (the volume's directory or file, named @what) encryption policy against /data/app's. Read only. */
static int policy(int fd, const char *what)
{
	struct vol_policy p, app;
	const char *why;
	int afd, e;

	if (test_mode) {
		say("info", "encryption policy of %s not read (test mode)", what);
		return 0;
	}
	afd = open("/data/app", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (afd < 0)
		return stop("open /data/app: %s", strerror(errno));
	e = ioctl(afd, FS_IOC_GET_ENCRYPTION_POLICY, &app) ? errno : 0;
	close(afd);
	if (e)
		return stop("encryption policy of /data/app: %s", strerror(e));
	if (ioctl(fd, FS_IOC_GET_ENCRYPTION_POLICY, &p))
		return stop("encryption policy of %s: %s", what,
			    errno == ENODATA ? "none (no per-file encryption)" : strerror(errno));
	why = vol_policy_check(&p, &app);
	if (why)
		return stop("%s: %s; the loader would leave the volume out", what, why);
	say("info", "%s has /data/app's encryption policy", what);
	return 0;
}

/* The SELinux label of @p (shown as @what), for the log */
static void label(const char *p, const char *what)
{
	char l[256];
	ssize_t n = lgetxattr(p, "security.selinux", l, sizeof(l) - 1);

	if (n <= 0) {
		say("info", "SELinux label of %s: none (%s)", what, n < 0 ? strerror(errno) : "empty");
		return;
	}
	l[n] = 0;
	say("info", "SELinux label of %s: %s", what, l);
}

/* The directory @p (shown as @what): its policy against /data/app's, then its label */
static int dir_policy(const char *p, const char *what)
{
	int fd = open(p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	int r;

	if (fd < 0)
		return stop("open %s: %s", what, strerror(errno));
	r = policy(fd, what);
	close(fd);
	if (!r)
		label(p, what);
	return r;
}

static int set_pin(int fd, uint32_t on, uint32_t *failures)
{
	int r;

	if (test_mode) {
		*failures = 0;
		return 0;
	}
	r = ioctl(fd, F2FS_IOC_SET_PIN_FILE, &on);
	if (r < 0)
		return -errno;
	*failures = r;
	return 0;
}

static int pin(int fd, uint32_t *failures)
{
	return set_pin(fd, 1, failures);
}

/* Pin; a GC-failure count above zero is reset by unpinning and pinning again */
static int pin_reset(int fd, uint32_t *failures)
{
	uint32_t was, ignored;
	int r;

	r = pin(fd, &was);
	if (r || !was) {
		*failures = was;
		return r;
	}
	r = set_pin(fd, 0, &ignored);
	if (!r)
		r = pin(fd, failures);
	if (!r)
		say("info", "pin GC-failure count %u reset to %u", was, *failures);
	return r;
}

static int read_full(int fd, uint8_t *buf, size_t n, off_t off)
{
	while (n) {
		ssize_t r = pread(fd, buf, n, off);

		if (r <= 0)
			return r < 0 ? -errno : -EIO;
		buf += r;
		n -= r;
		off += r;
	}
	return 0;
}

static int write_full(int fd, const uint8_t *buf, size_t n, off_t off)
{
	while (n) {
		ssize_t r = pwrite(fd, buf, n, off);

		if (r <= 0)
			return r < 0 ? -errno : -EIO;
		buf += r;
		n -= r;
		off += r;
	}
	return 0;
}

/* The checks' flag values are the kernel's, since fiemap() hands the flags over as they are */
_Static_assert(VOL_FE_LAST == FIEMAP_EXTENT_LAST && VOL_FE_UNKNOWN == FIEMAP_EXTENT_UNKNOWN &&
	       VOL_FE_DELALLOC == FIEMAP_EXTENT_DELALLOC && VOL_FE_ENCODED == FIEMAP_EXTENT_ENCODED &&
	       VOL_FE_DATA_ENCRYPTED == FIEMAP_EXTENT_DATA_ENCRYPTED &&
	       VOL_FE_NOT_ALIGNED == FIEMAP_EXTENT_NOT_ALIGNED && VOL_FE_DATA_INLINE == FIEMAP_EXTENT_DATA_INLINE &&
	       VOL_FE_DATA_TAIL == FIEMAP_EXTENT_DATA_TAIL && VOL_FE_UNWRITTEN == FIEMAP_EXTENT_UNWRITTEN &&
	       VOL_FE_SHARED == FIEMAP_EXTENT_SHARED, "FIEMAP flag values");

/* FIEMAP of the whole file (synced): its physical runs, the first VOL_MAX_EXTENTS into e[], all counted in *n */
static int fiemap(int fd, uint64_t size, struct vol_extent *e, unsigned int *n)
{
	struct vol_runs runs = {.e = e, .max = VOL_MAX_EXTENTS};
	struct fiemap *fm = malloc(sizeof(*fm) + FIEMAP_CHUNK * sizeof(struct fiemap_extent));
	uint64_t at = 0;
	int err = fm ? 0 : -ENOMEM;

	while (!err && at < size && !(runs.last.flags & VOL_FE_LAST)) {
		memset(fm, 0, sizeof(*fm));
		fm->fm_start = at;
		fm->fm_length = size - at;
		fm->fm_flags = FIEMAP_FLAG_SYNC;
		fm->fm_extent_count = FIEMAP_CHUNK;
		if (ioctl(fd, FS_IOC_FIEMAP, fm) < 0) {
			err = -errno;
			break;
		}
		if (!fm->fm_mapped_extents)
			break;
		for (unsigned int i = 0; i < fm->fm_mapped_extents; i++) {
			const struct fiemap_extent *x = &fm->fm_extents[i];
			/* all the flags: the checks accept ENCODED only beside DATA_ENCRYPTED */
			struct vol_extent v = {x->fe_logical, x->fe_physical, x->fe_length, x->fe_flags};

			vol_runs_add(&runs, &v);
		}
		if (runs.last.logical + runs.last.length <= at)
			err = -EIO;	/* an answer that does not get on */
		at = runs.last.logical + runs.last.length;
	}
	*n = runs.n;
	free(fm);
	return err;
}

/* A file of more runs than Linux takes: what it has, the limit, why */
static int fragmented(const char *what, unsigned int n)
{
	return stop("extents: %s is in %u pieces on the storage, Linux takes at most %u: Android's free space is too "
		    "fragmented for this size; delete some files, or choose a smaller size", what, n, VOL_MAX_EXTENTS);
}

static void hex(char *out, const uint8_t *in, size_t n)
{
	for (size_t i = 0; i < n; i++)
		sprintf(out + 2 * i, "%02x", in[i]);
}

/* Every canary through the filesystem; the nonce is taken from group 0's first */
static int canaries(int fd, uint64_t n_groups, uint8_t *nonce, uint64_t *bad)
{
	uint8_t blk[VOL_BLOCK];
	int r;

	r = read_full(fd, blk, VOL_BLOCK, 0);
	if (r)
		return r;
	memcpy(nonce, blk + 32, 16);
	for (uint64_t g = 0; g < n_groups; g++) {
		/* The next batch's reads all started before the first is waited for; only a hint, checked below */
		for (uint64_t a = g; !(g % CANARY_BATCH) && a < g + CANARY_BATCH && a < n_groups; a++) {
			posix_fadvise(fd, a * VOL_GROUP_BYTES, VOL_BLOCK, POSIX_FADV_WILLNEED);
			posix_fadvise(fd, (a + 1) * VOL_GROUP_BYTES - VOL_BLOCK, VOL_BLOCK, POSIX_FADV_WILLNEED);
		}
		for (uint32_t which = 0; which < 2; which++) {
			off_t off = g * VOL_GROUP_BYTES + (which ? VOL_GROUP_BYTES - VOL_BLOCK : 0);

			r = read_full(fd, blk, VOL_BLOCK, off);
			if (r)
				return r;
			if (!vol_canary_ok(blk, which, g, n_groups, nonce)) {
				*bad = g;
				return -EBADMSG;
			}
		}
	}
	return 0;
}

static int check(void)
{
	static struct vol_extent ext[VOL_MAX_EXTENTS];
	char nonce_hex[33];
	uint8_t nonce[16];
	uint32_t failures;
	uint64_t bad = 0, size, n_groups;
	unsigned int n_ext = 0;
	const char *why;
	struct stat st;
	int fd, r;

	fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return errno == ENOENT ? stop("no volume") : stop("open: %s", strerror(errno));
	if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
		close(fd);
		return stop("not a regular file");
	}
	r = policy(fd, VOL_PATH);
	if (r) {
		close(fd);
		return r;
	}
	label(path, VOL_PATH);
	size = st.st_size;
	if (size < VOL_MIN_BYTES || size > VOL_MAX_BYTES || size % VOL_GROUP_BYTES) {
		close(fd);
		return stop("size %llu bytes: a volume is %llu to %llu in steps of %llu", (unsigned long long)size,
			    (unsigned long long)VOL_MIN_BYTES, (unsigned long long)VOL_MAX_BYTES,
			    (unsigned long long)VOL_GROUP_BYTES);
	}
	n_groups = size / VOL_GROUP_BYTES;
	r = pin_reset(fd, &failures);
	if (r) {
		close(fd);
		return stop("pin: %s", strerror(-r));
	}
	r = fiemap(fd, size, ext, &n_ext);
	if (r) {
		close(fd);
		return stop("FIEMAP: %s", strerror(-r));
	}
	if (n_ext > VOL_MAX_EXTENTS) {
		close(fd);
		return fragmented("the volume", n_ext);
	}
	why = vol_extents_check(ext, n_ext, size);
	if (why && !test_mode) {
		close(fd);
		return stop("extents: %s", why);
	}
	if (why)
		say("info", "extents (test mode, not f2fs): %s", why);
	/* Read the canaries from the storage, not from cached pages */
	posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
	r = canaries(fd, n_groups, nonce, &bad);
	close(fd);
	if (r == -EBADMSG)
		return stop("canary of group %llu does not match", (unsigned long long)bad);
	if (r)
		return stop("read: %s", strerror(-r));
	hex(nonce_hex, nonce, 16);
	printf("OQVR_VOLUME_FACT ino %llu\n", (unsigned long long)st.st_ino);
	printf("OQVR_VOLUME_FACT size %llu\n", (unsigned long long)size);
	printf("OQVR_VOLUME_FACT nonce %s\n", nonce_hex);
	printf("OQVR_VOLUME_FACT pin_failures %u\n", failures);
	printf("OQVR_VOLUME_FACT extents %u\n", n_ext);
	say("ok", "volume of %llu MiB: pinned, %u extents, %llu groups with every canary",
	    (unsigned long long)(size >> 20), n_ext, (unsigned long long)n_groups);
	return 0;
}

/*
 * Room for the volume: userdata must keep at least MARGIN free after it, the larger of FREE_MIN and a tenth of the
 * filesystem. Test mode may set OQVR_TEST_FREE_BYTES and OQVR_TEST_TOTAL_BYTES in place of statvfs.
 */
#define FREE_MIN	(4ull << 30)

/* The free bytes of the filesystem at @p (shown as @what) and the margin that must stay free */
static int room(const char *p, const char *what, uint64_t *avail, uint64_t *margin)
{
	const char *tf = test_mode ? getenv("OQVR_TEST_FREE_BYTES") : NULL;
	const char *tt = test_mode ? getenv("OQVR_TEST_TOTAL_BYTES") : NULL;
	uint64_t total;
	struct statvfs v;

	if (tf && tt) {
		*avail = strtoull(tf, NULL, 10);
		total = strtoull(tt, NULL, 10);
	} else {
		if (statvfs(p, &v))
			return stop("statvfs %s: %s", what, strerror(errno));
		*avail = (uint64_t)v.f_bavail * v.f_frsize;
		total = (uint64_t)v.f_blocks * v.f_frsize;
	}
	*margin = total / 10 > FREE_MIN ? total / 10 : FREE_MIN;
	return 0;
}

static int room_for(uint64_t size)
{
	uint64_t avail, margin;

	if (room(dir, VOL_DIR, &avail, &margin))
		return 1;
	if (avail < size || avail - size < margin)
		return stop("not enough free space: %llu MiB free, the volume needs %llu MiB and %llu MiB must stay free",
			    (unsigned long long)(avail >> 20), (unsigned long long)(size >> 20),
			    (unsigned long long)(margin >> 20));
	say("info", "free space: %llu MiB, %llu MiB left after the volume", (unsigned long long)(avail >> 20),
	    (unsigned long long)((avail - size) >> 20));
	return 0;
}

/*
 * The lock on VOL_DIR of a followed create, an import and a delete: the descriptor (held until the process ends), or
 * -errno: -EWOULDBLOCK while another one runs. Two at once would take each other's temporary file.
 */
static int dir_lock(void)
{
	int fd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);

	if (fd < 0)
		return -errno;
	if (flock(fd, LOCK_EX | LOCK_NB)) {
		int e = errno;

		close(fd);
		return -e;
	}
	return fd;
}

/* That lock, or a stop: 0 when this process has it */
static int alone(void)
{
	int fd = dir_lock();

	if (fd == -EWOULDBLOCK)
		return stop("another create, import or delete is still running: wait until it ends");
	return fd < 0 ? stop("lock %s: %s", VOL_DIR, strerror(-fd)) : 0;
}

static int create(const char *mib_s, int follow)
{
	static struct vol_extent ext[VOL_MAX_EXTENTS];
	uint8_t nonce[16], *group;
	uint64_t size, n_groups;
	unsigned int n_ext = 0;
	uint32_t failures;
	struct stat st;
	char *endp;
	unsigned long mib;
	int fd, r;

	errno = 0;
	mib = strtoul(mib_s, &endp, 10);
	if (errno || *endp || !mib || mib % 2)
		return stop("size must be a whole even number of MiB");
	if (mib < VOL_MIN_BYTES >> 20 || mib > VOL_MAX_BYTES >> 20)
		return stop("size %lu MiB: a volume is %llu to %llu MiB", mib, (unsigned long long)VOL_MIN_BYTES >> 20,
			    (unsigned long long)VOL_MAX_BYTES >> 20);
	size = (uint64_t)mib << 20;
	n_groups = size / VOL_GROUP_BYTES;
	/* Before anything is written: the parent's policy is the one a new directory inherits */
	if (dir_policy(parent, VOL_PARENT))
		return 1;
	if (mkdir(dir, 0700) && errno != EEXIST)
		return stop("mkdir: %s", strerror(errno));
	if (lstat(dir, &st) || !S_ISDIR(st.st_mode))
		return stop("%s is not a directory", VOL_DIR);
	/* A directory that was there with another policy: removed again if it is empty */
	if (dir_policy(dir, VOL_DIR)) {
		rmdir(dir);
		return 1;
	}
	if (follow && alone())
		return 1;
	if (!lstat(path, &st))
		return stop("a volume exists already");
	if (errno != ENOENT)
		return stop("stat: %s", strerror(errno));
	if (getrandom(nonce, sizeof(nonce), 0) != sizeof(nonce))
		return stop("no random nonce");
	/* A leftover of an interrupted create is never a volume */
	if (unlink(tmp) && errno != ENOENT)
		return stop("unlink %s: %s", VOL_TMP, strerror(errno));
	if (room_for(size))
		return 1;
	group = calloc(1, VOL_GROUP_BYTES);
	if (!group)
		return stop("out of memory");
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		free(group);
		return stop("create: %s", strerror(errno));
	}
	/* Pinned before it has any block, so fallocate takes whole segments */
	r = pin(fd, &failures);
	if (r) {
		r = stop("pin: %s", strerror(-r));
		goto fail;
	}
	if (fallocate(fd, 0, 0, size)) {
		r = stop("fallocate %llu MiB: %s", (unsigned long long)mib, strerror(errno));
		goto fail;
	}
	/* The blocks are chosen now: too many pieces is known before anything is written */
	r = fiemap(fd, size, ext, &n_ext);
	if (r) {
		r = stop("FIEMAP: %s", strerror(-r));
		goto fail;
	}
	if (n_ext > VOL_MAX_EXTENTS) {
		r = fragmented("the new volume", n_ext);
		goto fail;
	}
	say("info", "allocated %lu MiB in %u pieces, writing %llu groups", mib, n_ext, (unsigned long long)n_groups);
	if (follow)
		printf("OQVR_VOLUME_FACT groups %llu\n", (unsigned long long)n_groups);
	for (uint64_t g = 0; g < n_groups; g++) {
		if (follow && !(g % FOLLOW_GROUPS))
			printf("OQVR_VOLUME_FACT written %llu\n", (unsigned long long)g);
		vol_canary_make(group, 0, g, n_groups, nonce);
		vol_canary_make(group + VOL_GROUP_BYTES - VOL_BLOCK, 1, g, n_groups, nonce);
		r = write_full(fd, group, VOL_GROUP_BYTES, g * VOL_GROUP_BYTES);
		if (r) {
			r = stop("write: %s", strerror(-r));
			goto fail;
		}
		if (g && !(g % 1024))
			say("info", "written %llu of %llu groups", (unsigned long long)g,
			    (unsigned long long)n_groups);
	}
	if (follow)
		printf("OQVR_VOLUME_FACT written %llu\n", (unsigned long long)n_groups);
	if (fsync(fd)) {
		r = stop("fsync: %s", strerror(errno));
		goto fail;
	}
	if (renameat2(AT_FDCWD, tmp, AT_FDCWD, path, RENAME_NOREPLACE)) {
		r = errno == EEXIST ? stop("a volume exists already") :
				      stop("rename: %s", strerror(errno));
		goto fail;
	}
	close(fd);
	free(group);
	fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd >= 0) {
		fsync(fd);
		close(fd);
	}
	r = check();
	if (r)
		unlink(path);
	return r;
fail:
	close(fd);
	free(group);
	unlink(tmp);
	return r;
}

static int delete(void)
{
	uint8_t blk[VOL_BLOCK];
	struct stat st;
	int fd, r;

	if (!access(dir, F_OK) && alone())
		return 1;
	if (!unlink(tmp))
		say("info", "removed an unfinished create");
	else if (errno != ENOENT)
		return stop("unlink %s: %s", VOL_TMP, strerror(errno));
	fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return errno == ENOENT ? (rmdir(dir), say("ok", "no volume"), 0) :
					 stop("open: %s", strerror(errno));
	r = fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < (off_t)VOL_GROUP_BYTES ||
		read_full(fd, blk, VOL_BLOCK, 0);
	close(fd);
	if (r || !vol_canary_ok(blk, 0, 0, st.st_size / VOL_GROUP_BYTES, blk + 32))
		return stop("the file does not start with a volume canary; not removed");
	if (unlink(path))
		return stop("unlink: %s", strerror(errno));
	rmdir(dir);
	say("ok", "volume removed");
	return 0;
}

/* Read only: whether the volume's place takes a volume. Writes nothing. */
static int probe(void)
{
	struct statvfs v;
	struct stat st;

	if (dir_policy(parent, VOL_PARENT))
		return 1;
	if (!lstat(dir, &st)) {
		if (!S_ISDIR(st.st_mode))
			return stop("%s is not a directory", VOL_DIR);
		if (dir_policy(dir, VOL_DIR))
			return 1;
	} else if (errno == ENOENT) {
		say("info", "%s is not there yet (create makes it)", VOL_DIR);
	} else {
		return stop("stat %s: %s", VOL_DIR, strerror(errno));
	}
	if (!lstat(path, &st)) {
		say("info", "volume: there (check reads it)");
		printf("OQVR_VOLUME_FACT volume there\n");
		printf("OQVR_VOLUME_FACT volume_size %llu\n", (unsigned long long)st.st_size);
	} else if (errno == ENOENT) {
		say("info", "volume: none");
		printf("OQVR_VOLUME_FACT volume none\n");
	} else {
		return stop("stat %s: %s", VOL_PATH, strerror(errno));
	}
	if (!lstat(tmp, &st))
		say("info", "an unfinished create is there (create or delete removes it)");
	if (!statvfs(parent, &v))
		say("info", "free space: %llu MiB of %llu MiB",
		    (unsigned long long)((uint64_t)v.f_bavail * v.f_frsize >> 20),
		    (unsigned long long)((uint64_t)v.f_blocks * v.f_frsize >> 20));
	say("ok", "%s takes a volume", VOL_DIR);
	return 0;
}

/* Read only: probe, then the numbers a size choice needs. Writes nothing (the lock is tried and let go at once). */
static int state(void)
{
	uint64_t avail, margin, reclaim = 0;
	const char *left = "none";
	struct stat st;
	int fd;

	if (probe())
		return 1;
	if (room(parent, VOL_PARENT, &avail, &margin))
		return 1;
	if (!lstat(tmp, &st)) {
		fd = dir_lock();
		if (fd < 0 && fd != -EWOULDBLOCK)
			return stop("lock %s: %s", VOL_DIR, strerror(-fd));
		left = fd < 0 ? "running" : "leftover";
		if (fd >= 0) {
			reclaim = (uint64_t)st.st_blocks * 512;
			close(fd);
		}
	} else if (errno != ENOENT) {
		return stop("stat %s: %s", VOL_TMP, strerror(errno));
	}
	printf("OQVR_VOLUME_FACT free %llu\n", (unsigned long long)avail);
	printf("OQVR_VOLUME_FACT keep %llu\n", (unsigned long long)margin);
	printf("OQVR_VOLUME_FACT reclaim %llu\n", (unsigned long long)reclaim);
	printf("OQVR_VOLUME_FACT unfinished %s\n", left);
	return 0;
}

/* ---- the read-only add-on image ---- */

/* The whole file read through the filesystem into @out (hex sha256); its first block must start with the magic */
static int addon_digest(int fd, uint64_t size, char out[65])
{
	static uint8_t buf[1 << 20];
	struct addon_sha256 s;
	uint64_t off = 0;
	int r;

	addon_sha256_init(&s);
	while (off < size) {
		size_t n = size - off < sizeof(buf) ? (size_t)(size - off) : sizeof(buf);

		r = read_full(fd, buf, n, off);
		if (r)
			return r;
		if (!off && memcmp(buf, ADDON_MAGIC, 4))
			return -EILSEQ;
		addon_sha256_update(&s, buf, n);
		off += n;
	}
	addon_sha256_hex(&s, out);
	return 0;
}

static int addon_size_ok(uint64_t size)
{
	return size >= VOL_BLOCK && size <= ADDON_MAX_BYTES;
}

static int addon_check(void)
{
	static struct vol_extent ext[VOL_MAX_EXTENTS];
	unsigned int n_ext = 0;
	char sha[65];
	const char *why;
	struct stat st;
	int fd, r;

	fd = open(a_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return errno == ENOENT ? stop("no add-on image") : stop("open: %s", strerror(errno));
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || (!test_mode && (st.st_uid || st.st_mode & 077))) {
		close(fd);
		return stop("not a regular file of root's, mode 0600");
	}
	r = policy(fd, ADDON_PATH);
	if (r) {
		close(fd);
		return r;
	}
	label(a_path, ADDON_PATH);
	if (!addon_size_ok(st.st_size)) {
		close(fd);
		return stop("size %llu: an add-on image is 4 KiB to 2 GiB", (unsigned long long)st.st_size);
	}
	r = fiemap(fd, st.st_size, ext, &n_ext);
	if (r) {
		close(fd);
		return stop("FIEMAP: %s", strerror(-r));
	}
	if (n_ext > VOL_MAX_EXTENTS) {
		close(fd);
		return fragmented("the add-on image", n_ext);
	}
	why = addon_extents_check(ext, n_ext, st.st_size);
	if (why && !test_mode) {
		close(fd);
		return stop("extents: %s; the loader would refuse it", why);
	}
	if (why)
		say("info", "extents (test mode, not f2fs): %s", why);
	posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
	r = addon_digest(fd, st.st_size, sha);
	close(fd);
	if (r == -EILSEQ)
		return stop("not a squashfs image");
	if (r)
		return stop("read: %s", strerror(-r));
	printf("OQVR_VOLUME_FACT addon_ino %llu\n", (unsigned long long)st.st_ino);
	printf("OQVR_VOLUME_FACT addon_size %llu\n", (unsigned long long)st.st_size);
	printf("OQVR_VOLUME_FACT addon_sha256 %s\n", sha);
	printf("OQVR_VOLUME_FACT addon_extents %u\n", n_ext);
	say("ok", "add-on image of %llu MiB: %u extents, sha256 %.12s", (unsigned long long)(st.st_size >> 20), n_ext,
	    sha);
	return 0;
}

/* The sha256 the user pushed beside the image: the first 64 characters of ADDON_SRC_SHA (sha256sum's form) */
static int addon_src_sha(char out[65])
{
	char line[128];
	FILE *f = fopen(a_src_sha, "re");
	int ok;

	if (!f)
		return stop("no %s (push the image's sha256 file there too)", ADDON_SRC_SHA);
	ok = fgets(line, sizeof(line), f) && strlen(line) >= 64;
	fclose(f);
	if (ok) {
		memcpy(out, line, 64);
		out[64] = 0;
	}
	if (!ok || !addon_sha256_ok(out) || (line[64] && line[64] != ' ' && line[64] != '\n'))
		return stop("%s does not start with a sha256", ADDON_SRC_SHA);
	return 0;
}

static int addon_import(void)
{
	static uint8_t buf[1 << 20];
	struct addon_sha256 s;
	char want[65], got[65];
	struct stat st;
	uint64_t size, off = 0;
	int in, fd, r;

	if (addon_src_sha(want))
		return 1;
	in = open(a_src, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (in < 0)
		return stop("open %s: %s", ADDON_SRC, strerror(errno));
	if (fstat(in, &st) || !S_ISREG(st.st_mode) || !addon_size_ok(st.st_size)) {
		close(in);
		return stop("%s is not a regular file of 4 KiB to 2 GiB", ADDON_SRC);
	}
	size = st.st_size;
	if (dir_policy(parent, VOL_PARENT))
		goto fail_in;
	if (mkdir(dir, 0700) && errno != EEXIST) {
		stop("mkdir: %s", strerror(errno));
		goto fail_in;
	}
	if (lstat(dir, &st) || !S_ISDIR(st.st_mode)) {
		stop("%s is not a directory", VOL_DIR);
		goto fail_in;
	}
	if (dir_policy(dir, VOL_DIR)) {
		rmdir(dir);
		goto fail_in;
	}
	if (alone())
		goto fail_in;
	if (!lstat(a_path, &st)) {
		stop("an add-on image exists already (delete it first)");
		goto fail_in;
	}
	if (unlink(a_tmp) && errno != ENOENT) {
		stop("unlink %s: %s", ADDON_TMP, strerror(errno));
		goto fail_in;
	}
	if (room_for(size))
		goto fail_in;
	fd = open(a_tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		stop("create: %s", strerror(errno));
		goto fail_in;
	}
	if (fallocate(fd, 0, 0, size)) {
		r = stop("fallocate: %s", strerror(errno));
		goto fail;
	}
	addon_sha256_init(&s);
	while (off < size) {
		size_t n = size - off < sizeof(buf) ? (size_t)(size - off) : sizeof(buf);

		r = read_full(in, buf, n, off);
		if (!r && !off && memcmp(buf, ADDON_MAGIC, 4)) {
			r = stop("%s is not a squashfs image", ADDON_SRC);
			goto fail;
		}
		if (!r)
			r = write_full(fd, buf, n, off);
		if (r) {
			r = stop("copy: %s", strerror(-r));
			goto fail;
		}
		addon_sha256_update(&s, buf, n);
		off += n;
	}
	addon_sha256_hex(&s, got);
	if (strcmp(got, want)) {
		r = stop("the pushed image's sha256 %.12s is not its sha256 file's %.12s", got, want);
		goto fail;
	}
	if (fsync(fd)) {
		r = stop("fsync: %s", strerror(errno));
		goto fail;
	}
	if (renameat2(AT_FDCWD, a_tmp, AT_FDCWD, a_path, RENAME_NOREPLACE)) {
		r = errno == EEXIST ? stop("an add-on image exists already") : stop("rename: %s", strerror(errno));
		goto fail;
	}
	close(fd);
	close(in);
	fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd >= 0) {
		fsync(fd);
		close(fd);
	}
	say("info", "copied %llu MiB, sha256 %.12s", (unsigned long long)(size >> 20), got);
	r = addon_check();
	if (r) {
		unlink(a_path);
		return r;
	}
	if (unlink(a_src) || unlink(a_src_sha))
		say("info", "the pushed files could not all be removed: %s", strerror(errno));
	else
		say("info", "removed the pushed image and its sha256 file");
	return 0;
fail:
	close(fd);
	unlink(a_tmp);
	close(in);
	return r;
fail_in:
	close(in);
	return 1;
}

static int addon_delete(void)
{
	uint8_t blk[4];
	struct stat st;
	int fd, r;

	if (!access(dir, F_OK) && alone())
		return 1;
	if (!unlink(a_tmp))
		say("info", "removed an unfinished import");
	else if (errno != ENOENT)
		return stop("unlink %s: %s", ADDON_TMP, strerror(errno));
	fd = open(a_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return errno == ENOENT ? (rmdir(dir), say("ok", "no add-on image"), 0) :
					 stop("open: %s", strerror(errno));
	r = fstat(fd, &st) || !S_ISREG(st.st_mode) || read_full(fd, blk, 4, 0);
	close(fd);
	if (r || memcmp(blk, ADDON_MAGIC, 4))
		return stop("the file is not a squashfs image; not removed");
	if (unlink(a_path))
		return stop("unlink: %s", strerror(errno));
	rmdir(dir);
	say("ok", "add-on image removed");
	return 0;
}

#include "logs.h"

int main(int argc, char **argv)
{
	int r;

	setvbuf(stdout, NULL, _IOLBF, 0);
	r = setup_paths();
	if (r)
		return end(r);
	if (argc == 3 && !strcmp(argv[1], "create"))
		return end(create(argv[2], 0));
	if (argc == 4 && !strcmp(argv[1], "create") && !strcmp(argv[3], "follow"))
		return end(create(argv[2], 1));
	if (argc == 2 && !strcmp(argv[1], "check"))
		return end(check());
	if (argc == 2 && !strcmp(argv[1], "delete"))
		return end(delete());
	if (argc == 2 && !strcmp(argv[1], "probe"))
		return end(probe());
	if (argc == 2 && !strcmp(argv[1], "state"))
		return end(state());
	if (argc == 2 && !strcmp(argv[1], "addon-import"))
		return end(addon_import());
	if (argc == 2 && !strcmp(argv[1], "addon-check"))
		return end(addon_check());
	if (argc == 2 && !strcmp(argv[1], "addon-delete"))
		return end(addon_delete());
	if (argc == 2 && !strcmp(argv[1], "logs"))
		return end(logs());
	fprintf(stderr, "usage: oqvr-volume create MIB [follow] | check | delete | probe | state | addon-import | addon-check | "
		"addon-delete | logs\n");
	return 2;
}
