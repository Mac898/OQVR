// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-rwvol: the app's read-write volume on Linux, as the kernel's userdata handoff left it.
 *
 *   oqvr-rwvol status          the handoff's volume line, the device, whether it is mounted, what it holds
 *   oqvr-rwvol open DIR        make ext4 on a new volume, once all of it read as zeros, or check an existing one with
 *                              e2fsck -p, then mount it on DIR; the first mount of a boot always follows one of the two
 *   oqvr-rwvol repair          e2fsck -f -y on the unmounted volume (after open refused a check)
 *   oqvr-rwvol format erase    new ext4 over the unmounted volume (its contents are lost), if it is one this program
 *                              formatted, or new and all zero
 *   oqvr-rwvol close           make it read-only, or else frozen (FIFREEZE: the journal written out and the
 *                              filesystem marked clean, writers held), so that a return to Android right after
 *                              leaves a clean filesystem whoever still uses it; then unmount it, flush the
 *                              device's cache, read the superblock back from the storage and remove the
 *                              device-mapper devices. Done (0) only if that superblock says clean, the flush went
 *                              through and no write of file data failed since the mount. A copy of a mount in a
 *                              service's own mount namespace keeps the devices, which is no failure; a mount still in
 *                              use here is. It may run more than once on a boot
 *   oqvr-rwvol system          stage 2's mount, once per boot (oqvr-bringup volume): as open, on VOLROOT, then the
 *                              volume's layout (sysdirs and the LAYOUT stamp, made on a new volume), the entries of
 *                              the image's /var/lib the volume lacks, and its home/ and var-lib/ bound on /home and
 *                              /var/lib (both still the image's read-only directories); any refusal undoes its mounts
 *   oqvr-rwvol write-test      the first-write check on a volume mounted by `system`: an earlier pattern file is read
 *                              back first (a mismatch stops here), then WT_BYTES of a new pattern (every 4 KiB block
 *                              names itself) written, fsync'd, read back past the page cache and compared; kept
 *   oqvr-rwvol --selftest      the pure parts (content probe, superblock state, mount table parsing, the handoff's status line, the
 *                              layout stamp, the write test's pattern)
 *
 * The one block device this program opens, formats, checks or mounts is DEV (/dev/mapper/qkx-vol): the linear
 * device the handoff makes over the volume's decrypted data blocks once every canary matched and the storage
 * driver's write list holds exactly those blocks. The node is made here if devtmpfs has none (its numbers from the
 * dm device whose name is qkx-vol in sysfs), and an existing node with other numbers is refused. No other device
 * path, partition or disk is ever named; the remaining device-mapper devices are removed by name only.
 *
 * open and close run e2fsprogs' mke2fs and e2fsck from LIBEXEC (not on PATH; the image keeps no other mkfs or fsck),
 * always with DEV as the device: `mke2fs -q -t ext4 -E nodiscard -L oqvr-vol` and `e2fsck -p` / `-f -y`. Mount
 * The first format is all or nothing: the filesystem leaves out the volume's last block, which says FMT_BUSY, on the
 * storage, before mke2fs starts and FMT_DONE after it ended, before the first mount. A volume that says FMT_BUSY
 * was never mounted and holds nothing: the format was cut short and is done again. How a filesystem was left (closed
 * cleanly, its journal to replay, errors recorded) is read from its superblock before e2fsck and is in the last line.
 * Mount
 * options: MNT_FLAGS and MNT_DATA (no discard, barriers on, ordered data, read-only on errors in the filesystem's own
 * blocks). A failed write of file data does not stop the rest (no data_err=abort: that would turn all of /home and
 * /var/lib read-only until the next boot for one file's bad block); the close reports it (data_lost). The mkfs, fsck and
 * mount steps need the image's root (LIBEXEC); status and close are static and run from anywhere, so the init can
 * call close on its way back to Android.
 *
 * The volume's layout (LAYOUT 1): at its top the stamp LAYOUT_FILE ("oqvr-volume layout 1"), home/ and var-lib/ (root,
 * 0755, as the image's /home and /var/lib), lost+found/ (mke2fs's), and write-test/ once a write test ran. A stamp
 * newer than LAYOUT is a later release's: the volume is then left unused (a later layout migrates from this one, never
 * the other way). /home holds the users' homes (the game stack: Steam, the Wine prefix, the library and the saves);
 * /var/lib the system's and its programs' state. The image's /var/lib entries are copied in only where the volume has
 * no entry of that name (its links too: /var/lib/bluetooth stays the image's link into RAM), so what a program saved
 * there stays and what a new release adds appears. Everything else stays the image's and RAM.
 *
 * Test mode: with OQVR_TEST_ROOT (a directory holding the file OQVR_TEST_ROOT) VOLROOT, /home and /var/lib are under it.
 *
 * Output: `OQVR_RWVOL info|ok|stop|idle TEXT` lines and last `OQVR_RWVOL_END RC`: 0 done, 1 not (the last `stop` line
 * says why), 3 (close only) this boot never mounted the volume, so nothing was closed (the `idle` line: how it is).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>

#define DEV		"/dev/mapper/qkx-vol"
#define DM_NAME		"qkx-vol"
#define DM_CONTROL	"/dev/mapper/control"
#define STATUS		"/sys/kernel/quest2_handoff/status"
#define LIBEXEC		"/usr/libexec/oqvr-rwvol"
#define MKE2FS		LIBEXEC "/mke2fs"
#define E2FSCK		LIBEXEC "/e2fsck"
#define MNT_FLAGS	(MS_NOATIME | MS_NODEV | MS_NOSUID)
#define MNT_DATA	"nodiscard,barrier=1,data=ordered,errors=remount-ro"
#ifndef FIFREEZE
#define FIFREEZE	_IOWR('X', 119, int)	/* linux/fs.h's; that header clashes with sys/mount.h */
#endif
#define PROBE_BYTES	(1u << 20)
#define BLANK_BYTES	(4u << 20)	/* read at a time */
#define GROUP_BLOCKS	510u		/* of a 2 MiB group, without its two canary blocks */
#define EXT_MAGIC_OFF	(1024 + 56)
/* The volume's last block, which its filesystem leaves out: a format is under way, or ended */
#define FMT_BUSY	"OQVR-FORMATTING"
#define FMT_DONE	"OQVR-FORMATTED."
#define FMT_LEN		16u
/*
 * In RAM, what this boot did with the volume, one letter and for some the words: '1' mounted, '0' closed and clean,
 * 'L' mounted and written data may be lost (what was measured), 'S' being set up (which step); not there: never mounted
 */
#define USED_FILE	"/run/oqvr-rwvol-used"
#define WORDS		512
#define RC_IDLE		3	/* close: this boot never mounted the volume, so there was nothing to close */
#define SB_BLOCK	4096u
/* system: where the whole volume is mounted (root only), its stamp, the image's /var/lib entries copied at most */
#define VOLROOT		"/run/oqvr-vol"
#define LAYOUT_FILE	"oqvr-layout"
#define LAYOUT		1
#define SEED_BYTES	(64ull << 20)
#define SEED_DEPTH	16
#define SEED_NEW	".oqvr-seed.new"	/* the name an entry has until it is complete */
/* write-test: its directory and file at the volume's top, the size, the block each names itself in */
#define WT_DIR		"write-test"
#define WT_FILE		"pattern"
#define WT_BYTES	(16u << 20)
#define WT_BLOCK	4096u
#define WT_MAGIC	"OQVRWT01"

/* The volume's directories and where `system` binds them: the users' homes and the system's state */
static const struct sysdir {
	const char *dir, *target;
} sysdirs[] = {{"home", "/home"}, {"var-lib", "/var/lib"}};
#define N_SYSDIRS	(sizeof(sysdirs) / sizeof(sysdirs[0]))
static char troot[512];		/* test mode: the root of VOLROOT and the targets */

/* A system path (VOLROOT, a bind target), under the test root in test mode */
static void sys_path(char *buf, size_t len, const char *p)
{
	snprintf(buf, len, "%s%s", troot, p);
}

/* The devices the handoff may have made for the volume, removed by close in this order (users first) */
static const char *const dm_names[] = {"qkx-vol", "qkx-volc", "qkx-volt", "qkx-volc-ro", "qkx-volt-ro"};

static void say(const char *kind, const char *fmt, ...)
{
	va_list ap;

	printf("OQVR_RWVOL %s ", kind);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

static int end(int rc)
{
	printf("OQVR_RWVOL_END %d\n", rc);
	return rc;
}

/* --- pure parts ------------------------------------------------------------------------------------------- */

enum content { C_ZERO, C_EXT, C_PART, C_OTHER };

/* What the first bytes of the device hold: all zero (a new volume), an ext2/3/4 superblock, a first format
 * that was cut short, or anything else */
static enum content probe(const unsigned char *b, size_t n)
{
	size_t i;

	if (n > EXT_MAGIC_OFF + 1 && b[EXT_MAGIC_OFF] == 0x53 && b[EXT_MAGIC_OFF + 1] == 0xef)
		return C_EXT;
	for (i = 0; i < n; i++)
		if (b[i])
			return C_OTHER;
	return C_ZERO;
}

/* What an ext4 superblock says about how the filesystem was left */
struct super {
	int ext;		/* 1: there is one */
	int valid, errors;	/* s_state: cleanly unmounted (or journalled), errors seen */
	int recover;		/* the journal has something to replay: not closed */
	unsigned int n_errors;	/* s_error_count */
	unsigned long long bytes;	/* the filesystem's size */
};

static unsigned int le(const unsigned char *b, int n)
{
	unsigned int v = 0;

	while (n--)
		v = v << 8 | b[n];
	return v;
}

/* @b: the filesystem's first SB_BLOCK bytes */
static void super_parse(const unsigned char *b, struct super *s)
{
	const unsigned char *sb = b + 1024;
	unsigned int state = le(sb + 0x3a, 2);

	memset(s, 0, sizeof(*s));
	s->ext = le(sb + 0x38, 2) == 0xef53;
	if (!s->ext)
		return;
	s->valid = !!(state & 1);
	s->errors = !!(state & 2);
	s->recover = !!(le(sb + 0x60, 4) & 4);
	s->n_errors = le(sb + 0x194, 4);
	s->bytes = ((unsigned long long)le(sb + 0x150, 4) << 32 | le(sb + 4, 4)) << (10 + (le(sb + 0x18, 4) & 7));
}

static int super_clean(const struct super *s)
{
	return s->ext && s->valid && !s->errors && !s->recover;
}

/*
 * What the volume holds, from its start (@c, @s) and its last block (@tail) with @size its bytes. A filesystem as
 * large as the volume, as earlier releases made it, has a block of its own there: that one says nothing.
 */
static enum content judge(enum content c, const struct super *s, const unsigned char *tail, unsigned long long size)
{
	if (c == C_EXT && s->bytes > size - SB_BLOCK)
		return C_EXT;
	if (!memcmp(tail, FMT_BUSY, FMT_LEN))
		return C_PART;
	if (c == C_ZERO && !memcmp(tail, FMT_DONE, FMT_LEN))
		return C_OTHER;	/* its filesystem's start is gone: damaged, not new */
	return c;
}

/* @s in words, as the end of a sentence about the filesystem */
static const char *super_words(const struct super *s)
{
	static char w[96];

	if (!s->ext)
		return "no ext4 superblock";
	if (super_clean(s))
		return "closed cleanly";
	if (s->errors || !s->valid)
		snprintf(w, sizeof(w), "errors recorded (%u)%s", s->n_errors, s->recover ? ", its journal to replay" : "");
	else
		snprintf(w, sizeof(w), "not closed cleanly, its journal to replay");
	return w;
}

/* The kernel's octal escapes in a mount table field (\040 for a space and so on), in place */
static void unescape(char *s)
{
	char *o = s;

	while (*s) {
		if (s[0] == '\\' && s[1] >= '0' && s[1] <= '3' && s[2] >= '0' && s[2] <= '7' &&
		    s[3] >= '0' && s[3] <= '7') {
			*o++ = (char)((s[1] - '0') * 64 + (s[2] - '0') * 8 + (s[3] - '0'));
			s += 4;
		} else {
			*o++ = *s++;
		}
	}
	*o = 0;
}

/*
 * One /proc/self/mountinfo line: whether its device is maj:min, and then its mount point (unescaped) in @mnt.
 * Fields: id parent maj:min root mountpoint ...
 */
static int mountinfo_match(const char *line, unsigned int maj, unsigned int min, char *mnt, size_t mlen)
{
	unsigned int a, b;
	char root[4096], point[4096];

	if (sscanf(line, "%*u %*u %u:%u %4095s %4095s", &a, &b, root, point) != 4)
		return 0;
	if (a != maj || b != min)
		return 0;
	unescape(point);
	if (strlen(point) >= mlen)
		return 0;
	strcpy(mnt, point);
	return 1;
}

/* The handoff status file's `volume` line (after the word), or "" */
static void volume_line(const char *status, char *out, size_t olen)
{
	const char *p = status;

	*out = 0;
	while (p && *p) {
		if (!strncmp(p, "volume ", 7)) {
			size_t n = strcspn(p + 7, "\n");

			if (n >= olen)
				n = olen - 1;
			memcpy(out, p + 7, n);
			out[n] = 0;
			return;
		}
		p = strchr(p, '\n');
		if (p)
			p++;
	}
}

/* Whether that line says the handoff made qkx-vol read-write */
static int volume_rw(const char *line)
{
	return !strncmp(line, "read-write " DM_NAME ",", strlen("read-write " DM_NAME ","));
}

/* The layout stamp's version ("oqvr-volume layout N", N >= 1, one line), or -1 if the text is not one */
static int layout_parse(const char *s)
{
	char tail[8];
	int v, n = -1;

	if (sscanf(s, "oqvr-volume layout %d%n", &v, &n) != 1 || n < 0 || v < 1)
		return -1;
	if (sscanf(s + n, "%7s", tail) == 1)
		return -1;
	return v;
}

/*
 * The write test's block @idx of @total: WT_MAGIC, the run's 16-byte nonce, idx and total (little endian), then a
 * stream that depends on all three (xorshift64*), so a block read back from another place, run or file differs.
 */
static void wt_fill(unsigned char *b, const unsigned char nonce[16], uint32_t idx, uint32_t total)
{
	uint64_t a, c, x;
	size_t i;

	memset(b, 0, WT_BLOCK);
	memcpy(b, WT_MAGIC, 8);
	memcpy(b + 8, nonce, 16);
	for (i = 0; i < 4; i++) {
		b[24 + i] = (unsigned char)(idx >> (8 * i));
		b[28 + i] = (unsigned char)(total >> (8 * i));
	}
	memcpy(&a, nonce, 8);
	memcpy(&c, nonce + 8, 8);
	x = a ^ (c * 0x9e3779b97f4a7c15ull) ^ ((uint64_t)idx << 32 | total);
	if (!x)
		x = 0x2545f4914f6cdd1dull;
	for (i = 32; i < WT_BLOCK; i += 8) {
		x ^= x >> 12;
		x ^= x << 25;
		x ^= x >> 27;
		uint64_t v = x * 0x2545f4914f6cdd1dull;

		memcpy(b + i, &v, 8);
	}
}

/* Block @b as read back: 0 if it is block @idx of @total of the run @nonce, else -1 */
static int wt_check(const unsigned char *b, const unsigned char nonce[16], uint32_t idx, uint32_t total)
{
	static unsigned char want[WT_BLOCK];

	wt_fill(want, nonce, idx, total);
	return memcmp(b, want, WT_BLOCK) ? -1 : 0;
}

/* --- the system --------------------------------------------------------------------------------------------- */

static int read_small(const char *path, char *buf, size_t len)
{
	ssize_t n;
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0)
		return -1;
	n = read(fd, buf, len - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = 0;
	return 0;
}

/* The dm device named @name in sysfs: its numbers and read-only flag. 0 found, -1 not there. */
static int dm_find(const char *name, unsigned int *maj, unsigned int *min, int *ro)
{
	char p[512], v[256];
	struct dirent *e;
	DIR *d = opendir("/sys/block");
	int found = -1;

	if (!d)
		return -1;
	while ((e = readdir(d))) {
		if (strncmp(e->d_name, "dm-", 3))
			continue;
		snprintf(p, sizeof(p), "/sys/block/%s/dm/name", e->d_name);
		if (read_small(p, v, sizeof(v)))
			continue;
		v[strcspn(v, "\n")] = 0;
		if (strcmp(v, name))
			continue;
		snprintf(p, sizeof(p), "/sys/block/%s/dev", e->d_name);
		if (read_small(p, v, sizeof(v)) || sscanf(v, "%u:%u", maj, min) != 2)
			continue;
		snprintf(p, sizeof(p), "/sys/block/%s/ro", e->d_name);
		*ro = read_small(p, v, sizeof(v)) ? -1 : atoi(v);
		found = 0;
		break;
	}
	closedir(d);
	return found;
}

/* DEV as a block node with the numbers of qkx-vol: made if missing, refused if it is anything else */
static int dev_node(unsigned int maj, unsigned int min)
{
	struct stat st;

	if (!lstat(DEV, &st)) {
		if (!S_ISBLK(st.st_mode) || st.st_rdev != makedev(maj, min)) {
			say("stop", "%s exists and is not qkx-vol's device (%u:%u)", DEV, maj, min);
			return -1;
		}
		return 0;
	}
	if (errno != ENOENT) {
		say("stop", "%s: %s", DEV, strerror(errno));
		return -1;
	}
	if (mkdir("/dev/mapper", 0755) && errno != EEXIST) {
		say("stop", "mkdir /dev/mapper: %s", strerror(errno));
		return -1;
	}
	if (mknod(DEV, S_IFBLK | 0600, makedev(maj, min))) {
		say("stop", "mknod %s: %s", DEV, strerror(errno));
		return -1;
	}
	say("info", "made %s (%u:%u)", DEV, maj, min);
	return 0;
}

/* The mount points of maj:min, newest first (at most @max). Returns the count, -1 if the table is unreadable. */
static int mounts_of(unsigned int maj, unsigned int min, char (*mnt)[4096], int max)
{
	char line[8192];
	char found[64][4096];
	int n = 0, i;
	FILE *f = fopen("/proc/self/mountinfo", "re");

	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f))
		if (n < 64 && mountinfo_match(line, maj, min, found[n], sizeof(found[n])))
			n++;
	fclose(f);
	for (i = 0; i < n && i < max; i++)
		strcpy(mnt[i], found[n - 1 - i]);
	return n < max ? n : max;
}

/* e2fsprogs from LIBEXEC with this argv (argv[0] the path); stdin /dev/null. Returns its exit code, or -1. */
static int run(char *const argv[])
{
	static char *const envp[] = {"PATH=/usr/sbin:/usr/bin:/sbin:/bin", "LC_ALL=C", NULL};
	int status;
	pid_t pid;

	fflush(stdout);
	pid = fork();
	if (pid < 0)
		return -1;
	if (!pid) {
		int fd = open("/dev/null", O_RDONLY);

		if (fd >= 0) {
			dup2(fd, 0);
			close(fd);
		}
		dup2(1, 2);
		execve(argv[0], argv, envp);
		_exit(127);
	}
	if (waitpid(pid, &status, 0) < 0 || !WIFEXITED(status))
		return -1;
	return WEXITSTATUS(status);
}

/* The volume's last block set to @what (FMT_BUSY or FMT_DONE), after all written before it; on the storage at 0 */
static int fmt_mark(const char *what)
{
	static unsigned char b[SB_BLOCK];
	int fd = open(DEV, O_WRONLY | O_CLOEXEC), rc = 0;
	off_t end = fd < 0 ? -1 : lseek(fd, 0, SEEK_END);

	memset(b, 0, sizeof(b));
	memcpy(b, what, FMT_LEN);
	if (end < 0 || fsync(fd) || pwrite(fd, b, sizeof(b), end - SB_BLOCK) != (ssize_t)sizeof(b) || fsync(fd)) {
		say("stop", "the format's mark on %s: %s", DEV, strerror(errno));
		rc = -1;
	}
	if (fd >= 0)
		close(fd);
	return rc;
}

static int mkfs(int force)
{
	char kib[32];
	char *const a[] = {MKE2FS, "-q", "-t", "ext4", "-E", "nodiscard", "-L", "oqvr-vol", DEV, kib, NULL};
	char *const af[] = {MKE2FS, "-q", "-F", "-t", "ext4", "-E", "nodiscard", "-L", "oqvr-vol", DEV, kib, NULL};
	int fd = open(DEV, O_RDONLY | O_CLOEXEC), rc;
	off_t end = fd < 0 ? -1 : lseek(fd, 0, SEEK_END);

	if (fd >= 0)
		close(fd);
	if (end < (off_t)PROBE_BYTES) {
		say("stop", "the size of %s: %s", DEV, end < 0 ? strerror(errno) : "too small");
		return -1;
	}
	snprintf(kib, sizeof(kib), "%lluk", (unsigned long long)(end - SB_BLOCK) / 1024);
	if (fmt_mark(FMT_BUSY))
		return -1;
	rc = run(force ? af : a);
	if (rc) {
		say("stop", "mke2fs exit %d", rc);
		return -1;
	}
	if (fmt_mark(FMT_DONE))
		return -1;
	say("ok", "new ext4 on %s", DEV);
	return 0;
}

/* e2fsck -p (preen) or -f -y (repair). 0 clean, 1 something fixed, -1 errors left. */
static int fsck(int repair)
{
	char *const p[] = {E2FSCK, "-p", DEV, NULL};
	char *const y[] = {E2FSCK, "-f", "-y", DEV, NULL};
	int rc = run(repair ? y : p);

	if (rc >= 0 && rc <= 3) {
		say("ok", "e2fsck%s exit %d (%s)", repair ? " -f -y" : " -p", rc, rc ? "errors fixed" : "clean");
		return rc > 0;
	}
	say("stop", "e2fsck%s exit %d: errors left%s", repair ? " -f -y" : " -p", rc,
	    repair ? "" : "; `oqvr-rwvol repair` checks and fixes it");
	return -1;
}

static int read_all(int fd, unsigned char *b, size_t len, off_t at)
{
	size_t got = 0;
	ssize_t n = 1;

	while (got < len && (n = pread(fd, b + got, len - got, at + got)) > 0)
		got += n;
	if (got == len)
		return 0;
	say("stop", "read %s: %s", DEV, n < 0 ? strerror(errno) : "short");
	return -1;
}

static int formatted_here;	/* probe_dev: the last block says that a format of this program ended */

static int probe_dev(enum content *c)
{
	unsigned char *b = malloc(PROBE_BYTES + SB_BLOCK), *tail = b + PROBE_BYTES;
	enum content head;
	struct super s;
	off_t end;
	int fd, rc = -1;

	if (!b)
		return -1;
	fd = open(DEV, O_RDONLY | O_CLOEXEC);
	end = fd < 0 ? -1 : lseek(fd, 0, SEEK_END);
	if (end < (off_t)(PROBE_BYTES + SB_BLOCK)) {
		say("stop", "open %s: %s", DEV, end < 0 ? strerror(errno) : "too small");
	} else if (!read_all(fd, b, PROBE_BYTES, 0) && !read_all(fd, tail, SB_BLOCK, end - SB_BLOCK)) {
		super_parse(b, &s);
		head = probe(b, PROBE_BYTES);
		*c = judge(head, &s, tail, end);
		formatted_here = !memcmp(tail, FMT_DONE, FMT_LEN);
		if (*c == C_OTHER && head == C_ZERO)
			say("info", "its start is blank, yet it was formatted: damaged, not new");
		rc = 0;
	}
	if (fd >= 0)
		close(fd);
	free(b);
	return rc;
}

/*
 * The whole of a new volume read, before anything is written: the app wrote zeros, which a block of anything else in
 * Android's storage is not once it went through the volume's key. The canaries prove only the ends of each 2 MiB group;
 * this proves every block between them. 0 all zero, or -1 with a stop line.
 */
static int all_blank(void)
{
	struct timespec t0, t1;
	unsigned char *b;
	off_t end, at = 0;
	size_t i = 0, n;
	int fd, rc = -1;

	if (posix_memalign((void **)&b, SB_BLOCK, BLANK_BYTES))
		return -1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	fd = open(DEV, O_RDONLY | O_CLOEXEC | O_DIRECT);
	if (fd < 0 || pread(fd, b, SB_BLOCK, 0) != (ssize_t)SB_BLOCK) {	/* past the page cache where that works */
		if (fd >= 0)
			close(fd);
		fd = open(DEV, O_RDONLY | O_CLOEXEC);
	}
	end = fd < 0 ? -1 : lseek(fd, 0, SEEK_END);
	if (end <= 0) {
		say("stop", "open %s: %s", DEV, end < 0 ? strerror(errno) : "empty");
		goto out;
	}
	for (; at < end; at += n) {
		n = end - at < (off_t)BLANK_BYTES ? (size_t)(end - at) : BLANK_BYTES;
		if (read_all(fd, b, n, at))
			goto out;
		if (!b[0] && !memcmp(b, b + 1, n - 1))
			continue;
		while (!b[i])
			i++;
		at += i;
		say("stop", "block %llu of the new volume (group %llu) is not zero: it may not be the volume's own; nothing "
		    "written. Delete the volume in the app, and report this Quest OS build",
		    (unsigned long long)at / SB_BLOCK, (unsigned long long)at / SB_BLOCK / GROUP_BLOCKS);
		goto out;
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	say("info", "all %llu MiB of the new volume read as zeros in %ld s", (unsigned long long)end >> 20,
	    (long)(t1.tv_sec - t0.tv_sec));
	rc = 0;
out:
	if (fd >= 0)
		close(fd);
	free(b);
	return rc;
}

/* The filesystem's superblock as the storage has it (past the page cache where the device allows that) */
static int super_read(struct super *s)
{
	unsigned char *b;
	ssize_t n = -1;
	int fd, e = 0, k;

	if (posix_memalign((void **)&b, SB_BLOCK, SB_BLOCK))
		return -ENOMEM;
	for (k = 0; k < 2; k++) {
		fd = open(DEV, O_RDONLY | O_CLOEXEC | (k ? 0 : O_DIRECT));
		n = fd < 0 ? -1 : pread(fd, b, SB_BLOCK, 0);
		e = n < 0 ? errno : EIO;
		if (fd >= 0)
			close(fd);
		if (n == (ssize_t)SB_BLOCK || e != EINVAL)
			break;
	}
	if (n == (ssize_t)SB_BLOCK) {
		super_parse(b, s);
		e = 0;
	}
	free(b);
	return -e;
}

/*
 * The volume made ready to mount from what it holds (@c): a new or cut-short one formatted, an existing filesystem
 * through e2fsck -p, whose result must be a clean one. *@was: how it was found, in words. 0, or -1 with a stop line.
 */
static int prepare(enum content c, const char **was)
{
	struct super s;
	int r;

	if (c == C_ZERO || c == C_PART) {
		if (c == C_PART)
			say("info", "its format was cut short, before anything was stored: formatted again");
		*was = "new";
		/* a cut-short one was read before its format began */
		return c == C_ZERO && all_blank() ? -1 : mkfs(c == C_PART);
	}
	if (c == C_OTHER) {
		say("stop", "%s holds neither a filesystem nor zeros: %s; not mounted, nothing changed (%s makes a new one, "
		    "its contents are lost)", DEV, formatted_here ? "damaged" : "damaged, or not made by this program",
		    formatted_here ? "`oqvr-rwvol format erase`" : "Delete, then Create, in the app");
		return -1;
	}
	r = super_read(&s);
	if (r) {
		say("stop", "the superblock on %s: %s", DEV, strerror(-r));
		return -1;
	}
	say("info", "found %s", super_words(&s));
	r = fsck(0);
	if (r < 0)
		return -1;
	if (super_clean(&s))
		*was = r ? "closed cleanly last time, yet repaired now" : "closed cleanly last time";
	else if (s.errors || !s.valid)
		*was = r ? "errors last time, repaired" : "errors last time, checked and none left";
	else
		*was = r ? "not closed cleanly last time, repaired" : "not closed cleanly last time, journal replayed";
	r = super_read(&s);
	if (r || !super_clean(&s)) {
		say("stop", "after e2fsck the filesystem is still not clean (%s); not mounted",
		    r ? strerror(-r) : super_words(&s));
		return -1;
	}
	return 0;
}

/* A start without the app: the starter names the system it took on the kernel's command line */
static int cmdline_cold(const char *cmd)
{
	static const char w[] = "oqvr_system=";

	for (const char *p = cmd; (p = strstr(p, w)); p++)
		if (p == cmd || p[-1] == ' ')
			return 1;
	return 0;
}

/* There qkx-vol is the state partition that oqvr-state opened, a LUKS2 mapping by its dm uuid */
static int cold_start(void)
{
	char cmd[4096];

	return !read_small("/proc/cmdline", cmd, sizeof(cmd)) && cmdline_cold(cmd);
}

static int ready_cold(unsigned int *maj, unsigned int *min)
{
	char p[128], v[256];
	int ro;

	if (dm_find(DM_NAME, maj, min, &ro)) {
		say("stop", "the state partition is not open");
		return -1;
	}
	snprintf(p, sizeof(p), "/sys/dev/block/%u:%u/dm/uuid", *maj, *min);
	if (read_small(p, v, sizeof(v)) || strncmp(v, "CRYPT-LUKS2-", 12)) {
		say("stop", "%s is not an opened LUKS2 partition", DM_NAME);
		return -1;
	}
	if (ro != 0) {
		say("stop", "%s is read-only", DM_NAME);
		return -1;
	}
	return dev_node(*maj, *min);
}

/* The checks every verb but close needs: the handoff made qkx-vol read-write, its node is DEV */
static int ready(unsigned int *maj, unsigned int *min)
{
	char st[4096], line[512];
	int ro;

	if (cold_start())
		return ready_cold(maj, min);
	if (read_small(STATUS, st, sizeof(st))) {
		say("stop", "no %s (kernel without the userdata handoff)", STATUS);
		return -1;
	}
	volume_line(st, line, sizeof(line));
	if (!volume_rw(line)) {
		say("stop", "no read-write volume this boot (handoff: %s)", *line ? line : "no volume line");
		return -1;
	}
	if (dm_find(DM_NAME, maj, min, &ro)) {
		say("stop", "the handoff names a volume but there is no %s device", DM_NAME);
		return -1;
	}
	if (ro != 0) {
		say("stop", "%s is read-only", DM_NAME);
		return -1;
	}
	return dev_node(*maj, *min);
}

static int status(void)
{
	char st[4096], line[512], mnt[4][4096];
	unsigned int maj, min;
	enum content c;
	int ro, n, i;

	if (read_small(STATUS, st, sizeof(st))) {
		say("info", "no %s (kernel without the userdata handoff)", STATUS);
		return 0;
	}
	volume_line(st, line, sizeof(line));
	say("info", "handoff volume: %s", *line ? line : "no volume line");
	if (dm_find(DM_NAME, &maj, &min, &ro)) {
		say("info", "no %s device", DM_NAME);
		return 0;
	}
	say("info", "%s %u:%u %s", DM_NAME, maj, min, ro == 0 ? "read-write" : "read-only");
	n = mounts_of(maj, min, mnt, 4);
	for (i = 0; i < n; i++)
		say("info", "mounted on %s", mnt[i]);
	if (n > 0) {
		char root[600], p[700];
		int fd;
		ssize_t k;

		sys_path(root, sizeof(root), VOLROOT);
		snprintf(p, sizeof(p), "%s/%s", root, LAYOUT_FILE);
		fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
		if (fd >= 0) {
			k = read(fd, st, 63);
			close(fd);
			st[k > 0 ? k : 0] = 0;
			say("info", "layout %d", layout_parse(st));
		}
	}
	if (n <= 0 && !dev_node(maj, min) && !probe_dev(&c))
		say("info", "holds %s", c == C_ZERO ? "nothing yet (all zero)" : c == C_EXT ? "an ext2/3/4 filesystem" :
		    c == C_PART ? "a first format that was cut short" : "unknown data");
	return 0;
}

static int need_libexec(void)
{
	if (access(MKE2FS, X_OK) || access(E2FSCK, X_OK)) {
		say("stop", "no %s: run this in the image's root", LIBEXEC);
		return -1;
	}
	return 0;
}

static int not_mounted(unsigned int maj, unsigned int min)
{
	char mnt[1][4096];
	int n = mounts_of(maj, min, mnt, 1);

	if (n < 0) {
		say("stop", "no mount table");
		return -1;
	}
	if (n) {
		say("stop", "mounted on %s", mnt[0]);
		return -1;
	}
	return 0;
}

static int used_set(char c, const char *words)
{
	int fd = open(USED_FILE, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	int rc = fd < 0 || dprintf(fd, "%c%s", c, words) < 0 ? -1 : 0;

	if (rc)
		say("info", "%s: %s", USED_FILE, strerror(errno));
	if (fd >= 0)
		close(fd);
	return rc;
}

/* USED_FILE's letter, or 0 (this boot never mounted the volume); its words in @words */
static char used_get(char *words, size_t len)
{
	char b[WORDS + 1];

	*words = 0;
	if (read_small(USED_FILE, b, sizeof(b)))
		return errno == ENOENT ? 0 : '1';
	if (!b[0])
		return '1';
	snprintf(words, len, "%s", b + 1);
	return b[0];
}

/* ext4's count @what (warning_count) for the filesystem on the volume's device since its mount, -1 if unreadable */
static int fs_count(unsigned int min, const char *what)
{
	char p[128], v[32];

	snprintf(p, sizeof(p), "/sys/fs/ext4/dm-%u/%s", min, what);
	return read_small(p, v, sizeof(v)) ? -1 : atoi(v);
}

/*
 * Whether data written to the volume since its mount was lost. A failed write-out of file data leaves the filesystem
 * and its superblock clean, and neither the read-only remount nor the freeze returns it: only syncfs does, once, to the
 * first caller on the system. ext4 warns about each one too, and that count stays, so a count above 0 is taken as a loss
 * even if a program's own syncfs took the error. @fd: a directory of the mount @mnt, opened before the last write-out
 * (or -1, errno set). 1 lost (@words: what was measured, also kept in USED_FILE for a later close), 0 not.
 */
static int data_lost(const char *mnt, int fd, unsigned int min, char *words, size_t len)
{
	int e = fd < 0 || syncfs(fd) ? errno : 0, w = fs_count(min, "warning_count");
	char n[16];

	if (!e && w <= 0)
		return 0;
	snprintf(n, sizeof(n), "%d", w);
	snprintf(words, len, "file data may be lost: syncfs of %s: %s (errno %d, expected 0), ext4 warnings since the "
		 "mount: %s (expected 0)", mnt, e ? strerror(e) : "ok", e, w < 0 ? "unread" : n);
	used_set('L', words);
	return 1;
}

/*
 * The volume made ready (prepare) and mounted on @dir, with USED_FILE saying so from before the first write: a close that
 * comes meanwhile must not take it for a volume nobody touched. *@was as prepare.
 */
static int set_up(enum content c, const char *dir, const char **was)
{
	if (used_set('S', c == C_ZERO || c == C_PART ? "mke2fs" : c == C_EXT ? "e2fsck" : "a look at it")) {
		say("stop", "%s cannot be written, so a return could not tell how the volume was left; not mounted", USED_FILE);
		unlink(USED_FILE);
		return -1;
	}
	if (!prepare(c, was)) {
		if (!mount(DEV, dir, "ext4", MNT_FLAGS, MNT_DATA)) {
			used_set('1', "");
			say("ok", "%s mounted on %s (ext4, %s)", DEV, dir, MNT_DATA);
			return 0;
		}
		say("stop", "mount on %s: %s", dir, strerror(errno));
	}
	unlink(USED_FILE);	/* not mounted, and nothing runs on it any more */
	return -1;
}

static int do_open(const char *dir)
{
	const char *was;
	unsigned int maj, min;
	enum content c;
	struct stat st;

	if (dir[0] != '/' || lstat(dir, &st) || !S_ISDIR(st.st_mode)) {
		say("stop", "%s is not a directory (an absolute path)", dir);
		return 1;
	}
	if (need_libexec() || ready(&maj, &min) || not_mounted(maj, min) || probe_dev(&c))
		return 1;
	return set_up(c, dir, &was) ? 1 : 0;
}

static int do_repair(void)
{
	unsigned int maj, min;
	enum content c;

	if (need_libexec() || ready(&maj, &min) || not_mounted(maj, min) || probe_dev(&c))
		return 1;
	if (c != C_EXT) {
		say("stop", "%s holds no ext2/3/4 filesystem", DEV);
		return 1;
	}
	return fsck(1) < 0 ? 1 : 0;
}

static int do_format(void)
{
	unsigned int maj, min;
	enum content c;

	if (need_libexec() || ready(&maj, &min) || not_mounted(maj, min) || probe_dev(&c))
		return 1;
	if (c == C_OTHER && !formatted_here) {
		say("stop", "%s holds nothing this program made: not formatted (Delete, then Create, in the app)", DEV);
		return 1;
	}
	if (c == C_ZERO && all_blank())
		return 1;
	return mkfs(1) ? 1 : 0;
}

/* --- stage 2's mount (system) and the write test --------------------------------------------------------------- */

static int fsync_dir(const char *dir)
{
	int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC), r;

	if (fd < 0)
		return -1;
	r = fsync(fd);
	close(fd);
	return r;
}

/*
 * The volume's layout under @root (mounted): the stamp read (a newer layout than LAYOUT, or a stamp that is not one,
 * is a stop), sysdirs made where missing (root, 0755) and each a real directory, and on a volume without a stamp the
 * stamp written last. Writes nothing but those directories and the stamp.
 */
static int layout(const char *root, int *ver)
{
	char p[700], q[720], buf[64];
	struct stat st;
	ssize_t n;
	size_t i;
	int fd, v = 0;

	snprintf(p, sizeof(p), "%s/%s", root, LAYOUT_FILE);
	fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd >= 0) {
		n = read(fd, buf, sizeof(buf) - 1);
		close(fd);
		buf[n > 0 ? n : 0] = 0;
		v = layout_parse(buf);
		if (v < 0) {
			say("stop", "%s is not a layout stamp; the volume is left unused", LAYOUT_FILE);
			return -1;
		}
		if (v > LAYOUT) {
			say("stop", "the volume has layout %d, newer than this release's (%d): a later release wrote it; "
			    "left unused", v, LAYOUT);
			return -1;
		}
		/* v == LAYOUT: nothing to migrate (a later layout migrates from here, one version at a time) */
	} else if (errno != ENOENT) {
		say("stop", "%s: %s", LAYOUT_FILE, strerror(errno));
		return -1;
	}
	for (i = 0; i < N_SYSDIRS; i++) {
		snprintf(q, sizeof(q), "%s/%s", root, sysdirs[i].dir);
		if (!mkdir(q, 0755)) {
			chmod(q, 0755);
			say("info", "made %s/ (root, 0755)", sysdirs[i].dir);
		} else if (errno != EEXIST) {
			say("stop", "mkdir %s/: %s", sysdirs[i].dir, strerror(errno));
			return -1;
		}
		if (lstat(q, &st) || !S_ISDIR(st.st_mode)) {
			say("stop", "the volume's %s is not a directory; left unused", sysdirs[i].dir);
			return -1;
		}
	}
	if (!v) {
		snprintf(q, sizeof(q), "%s.new", p);
		fd = open(q, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
		if (fd < 0 || dprintf(fd, "oqvr-volume layout %d\n", LAYOUT) < 0 || fsync(fd)) {
			say("stop", "the layout stamp: %s", strerror(errno));
			if (fd >= 0)
				close(fd);
			return -1;
		}
		close(fd);
		if (rename(q, p) || fsync_dir(root)) {
			say("stop", "the layout stamp: %s", strerror(errno));
			return -1;
		}
		say("ok", "layout %d stamped", LAYOUT);
		v = LAYOUT;
	}
	*ver = v;
	return 0;
}

/* Owner and mode of a copied entry as the image's (a link: owner only) */
static int own(int dfd, const char *name, const struct stat *s)
{
	if (fchownat(dfd, name, s->st_uid, s->st_gid, AT_SYMLINK_NOFOLLOW))
		return -1;
	return S_ISLNK(s->st_mode) ? 0 : fchmodat(dfd, name, s->st_mode & 07777, 0);
}

/* The entry made as SEED_NEW gets the image's owner and mode, is synced (@fd: its file, or -1) and only then @name */
static int seed_done(int dfd, const char *name, const struct stat *s, int fd)
{
	if (own(dfd, SEED_NEW, s) || (fd >= 0 && fsync(fd)))
		return -1;
	return renameat(dfd, SEED_NEW, dfd, name);
}

static int copy_file(int sfd, int dfd, const char *name, const struct stat *s)
{
	char buf[65536];
	ssize_t n;
	int in, out, rc = 0, e;

	in = openat(sfd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (in < 0)
		return -1;
	out = openat(dfd, SEED_NEW, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (out < 0) {
		e = errno;
		close(in);
		errno = e;
		return -1;
	}
	while (!rc && (n = read(in, buf, sizeof(buf))) > 0) {
		ssize_t w = write(out, buf, n);

		if (w != n) {
			if (w >= 0)
				errno = ENOSPC;	/* a short write: the volume is full */
			rc = -1;
		}
	}
	if (n < 0 || (!rc && seed_done(dfd, name, s, out)))
		rc = -1;
	e = errno;
	close(in);
	close(out);
	errno = e;
	return rc;
}

/*
 * After a copy that failed with @err: 0 when the volume is full (the entry is left out, the next mount tries it again),
 * else -1. The unfinished SEED_NEW is removed, or the next copy could not be made.
 */
static int seed_failed(int dfd, const char *path, int err)
{
	if (err == ENOSPC && (!unlinkat(dfd, SEED_NEW, 0) || errno == ENOENT ||
			      (errno == EISDIR && !unlinkat(dfd, SEED_NEW, AT_REMOVEDIR)))) {
		say("info", "var-lib%s left out: %s", path, strerror(err));
		return 0;
	}
	say("stop", "var-lib%s: %s", path, strerror(err));
	return -1;
}

/*
 * The image's /var/lib entries the volume lacks, copied into its var-lib/ (sfd and dfd: the two directories; @rel the
 * path below them for the lines): directories made and walked (at most SEED_DEPTH deep), links and files copied with
 * the image's owner and mode, at most *budget bytes in all. An entry of that name on the volume is never replaced (a
 * directory there is walked into; anything else is the volume's), so each is made as SEED_NEW and gets its name last:
 * one cut short (a write error, power lost) is removed and made again at the next mount. One that a full volume has no
 * room for is left out, so that the volume still mounts and space can be freed. Other file types are left out.
 */
static int seed(int sfd, int dfd, const char *rel, int depth, unsigned long long *budget)
{
	char path[1024], t[4096];
	struct dirent *e;
	struct stat ss, ds;
	ssize_t k;
	DIR *d;
	int s2, d2, have, rc = 0, sdup = dup(sfd);

	if (sdup < 0 || !(d = fdopendir(sdup))) {
		if (sdup >= 0)
			close(sdup);
		say("stop", "the image's /var/lib%s: %s", rel, strerror(errno));
		return -1;
	}
	if (!unlinkat(dfd, SEED_NEW, 0) || !unlinkat(dfd, SEED_NEW, AT_REMOVEDIR))
		say("info", "var-lib%s: a copy from the image that was cut short removed", rel);
	while (!rc && (e = readdir(d))) {
		const char *n = e->d_name;

		if (!strcmp(n, ".") || !strcmp(n, ".."))
			continue;
		snprintf(path, sizeof(path), "%s/%s", rel, n);
		if (fstatat(sfd, n, &ss, AT_SYMLINK_NOFOLLOW)) {
			say("stop", "the image's /var/lib%s: %s", path, strerror(errno));
			rc = -1;
			break;
		}
		have = !fstatat(dfd, n, &ds, AT_SYMLINK_NOFOLLOW);
		if (S_ISDIR(ss.st_mode)) {
			if (have && !S_ISDIR(ds.st_mode))
				continue;		/* the volume's own entry of that name */
			if (depth >= SEED_DEPTH) {
				say("stop", "the image's /var/lib%s is deeper than %d", path, SEED_DEPTH);
				rc = -1;
				break;
			}
			if (!have && (mkdirat(dfd, SEED_NEW, 0700) || seed_done(dfd, n, &ss, -1))) {
				rc = seed_failed(dfd, path, errno);
				continue;
			}
			if (!have)
				say("info", "var-lib%s/ from the image", path);
			s2 = openat(sfd, n, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
			d2 = openat(dfd, n, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
			if (s2 < 0 || d2 < 0) {
				say("stop", "var-lib%s: %s", path, strerror(errno));
				rc = -1;
			} else {
				rc = seed(s2, d2, path, depth + 1, budget);
			}
			if (s2 >= 0)
				close(s2);
			if (d2 >= 0)
				close(d2);
			continue;
		}
		if (have)
			continue;
		if (S_ISLNK(ss.st_mode)) {
			k = readlinkat(sfd, n, t, sizeof(t) - 1);
			if (k < 0 || (t[k] = 0, symlinkat(t, dfd, SEED_NEW)) || seed_done(dfd, n, &ss, -1)) {
				rc = seed_failed(dfd, path, errno);
			} else {
				say("info", "var-lib%s -> %s from the image", path, t);
			}
		} else if (S_ISREG(ss.st_mode)) {
			if ((unsigned long long)ss.st_size > *budget) {
				say("stop", "the image's /var/lib holds more than %llu MiB", SEED_BYTES >> 20);
				rc = -1;
			} else if (copy_file(sfd, dfd, n, &ss)) {
				rc = seed_failed(dfd, path, errno);
			} else {
				*budget -= ss.st_size;
				say("info", "var-lib%s from the image", path);
			}
		} else {
			say("info", "the image's /var/lib%s left out (not a directory, file or link)", path);
		}
	}
	closedir(d);
	return rc;
}

/* The mounts `system` made, newest first: @binds of the sysdirs, then the volume on @root */
static void undo(const char *root, size_t binds, unsigned int min)
{
	char tgt[600], words[WORDS];
	int fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);

	if (data_lost(root, fd, min, words, sizeof(words)))
		say("info", "%s", words);
	if (fd >= 0)
		close(fd);

	while (binds--) {
		sys_path(tgt, sizeof(tgt), sysdirs[binds].target);
		if (umount2(tgt, 0))
			say("info", "umount %s: %s", tgt, strerror(errno));
	}
	if (umount2(root, 0))
		say("info", "umount %s: %s", root, strerror(errno));
	else
		say("info", "unmounted %s again: nothing of the volume is in use", root);
}

static int do_system(void)
{
	const char *was;
	char root[600], tgt[600], src[700], img[600];
	unsigned long long budget = SEED_BYTES;
	unsigned int maj, min;
	enum content c;
	struct statvfs vs;
	struct stat st;
	size_t i, made = 0;
	int ver = 0, sfd, dfd, rc;

	umask(022);
	sys_path(root, sizeof(root), VOLROOT);
	if (need_libexec() || ready(&maj, &min) || not_mounted(maj, min))
		return 1;
	/* Once per boot, before anything else made them writable: the image's own read-only directories */
	for (i = 0; i < N_SYSDIRS; i++) {
		sys_path(tgt, sizeof(tgt), sysdirs[i].target);
		if (lstat(tgt, &st) || !S_ISDIR(st.st_mode)) {
			say("stop", "%s is not a directory", tgt);
			return 1;
		}
		if (statvfs(tgt, &vs) || !(vs.f_flag & ST_RDONLY)) {
			say("stop", "%s is writable already (not the image's read-only directory): the volume goes there "
			    "first, before its RAM copy", tgt);
			return 1;
		}
	}
	if (mkdir(root, 0700) && errno != EEXIST) {
		say("stop", "mkdir %s: %s", root, strerror(errno));
		return 1;
	}
	if (lstat(root, &st) || !S_ISDIR(st.st_mode)) {
		say("stop", "%s is not a directory", root);
		return 1;
	}
	if (probe_dev(&c))
		return 1;
	if (set_up(c, root, &was))
		return 1;
	if (layout(root, &ver)) {
		undo(root, 0, min);
		return 1;
	}
	sys_path(img, sizeof(img), "/var/lib");
	snprintf(src, sizeof(src), "%s/var-lib", root);
	sfd = open(img, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	dfd = open(src, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	rc = sfd < 0 || dfd < 0 ? (say("stop", "the image's /var/lib or the volume's var-lib: %s", strerror(errno)), -1)
				: seed(sfd, dfd, "", 0, &budget);
	if (sfd >= 0)
		close(sfd);
	if (dfd >= 0)
		close(dfd);
	if (rc) {
		undo(root, 0, min);
		return 1;
	}
	for (made = 0; made < N_SYSDIRS; made++) {
		snprintf(src, sizeof(src), "%s/%s", root, sysdirs[made].dir);
		sys_path(tgt, sizeof(tgt), sysdirs[made].target);
		/* A bind keeps the volume mount's own flags: noatime, nodev, nosuid */
		if (mount(src, tgt, NULL, MS_BIND, NULL)) {
			say("stop", "bind %s/ on %s: %s", sysdirs[made].dir, tgt, strerror(errno));
			undo(root, made, min);
			return 1;
		}
	}
	if (statvfs(root, &vs))
		memset(&vs, 0, sizeof(vs));
	say("ok", "system: home/ on %s, var-lib/ on %s (layout %d, %llu of %llu MiB free; %s)", sysdirs[0].target,
	    sysdirs[1].target, ver, (unsigned long long)vs.f_bavail * vs.f_frsize >> 20,
	    (unsigned long long)vs.f_blocks * vs.f_frsize >> 20, was);
	return 0;
}

/* The pattern file @fd (of @bytes) read back and compared: 0 every block matches, -1 not (the line says where) */
static int wt_verify(int fd, unsigned char *b, off_t bytes, const unsigned char *want_nonce, uint32_t *blocks)
{
	unsigned char nonce[16];
	uint32_t total = 0, i;
	size_t j;

	if (bytes < (off_t)WT_BLOCK || bytes % WT_BLOCK || pread(fd, b, WT_BLOCK, 0) != (ssize_t)WT_BLOCK ||
	    memcmp(b, WT_MAGIC, 8)) {
		say("stop", "write test: the pattern file's first block is not one of ours");
		return -1;
	}
	memcpy(nonce, b + 8, 16);
	for (j = 0; j < 4; j++)
		total |= (uint32_t)b[28 + j] << (8 * j);
	if (want_nonce && memcmp(nonce, want_nonce, 16)) {
		say("stop", "write test: the file read back is another run's");
		return -1;
	}
	if ((off_t)total * WT_BLOCK != bytes) {
		say("stop", "write test: the pattern names %u blocks, the file holds %lld bytes", total, (long long)bytes);
		return -1;
	}
	for (i = 0; i < total; i++) {
		if (pread(fd, b, WT_BLOCK, (off_t)i * WT_BLOCK) != (ssize_t)WT_BLOCK) {
			say("stop", "write test: read block %u: %s", i, strerror(errno));
			return -1;
		}
		if (wt_check(b, nonce, i, total)) {
			say("stop", "write test: block %u of %u reads back different", i, total);
			return -1;
		}
	}
	*blocks = total;
	return 0;
}

/* The file opened for its read back past the page cache: O_DIRECT, else its cached pages dropped first */
static int wt_open_back(const char *p, const char **how)
{
	int fd = open(p, O_RDONLY | O_DIRECT | O_NOFOLLOW | O_CLOEXEC);

	*how = "direct";
	if (fd < 0 && errno == EINVAL) {
		fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
		*how = "dropped";
		if (fd >= 0)
			posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
	}
	return fd;
}

static int do_write_test(void)
{
	char root[600], dir[700], p[720], q[730], mnt[4][4096];
	unsigned char nonce[16], *b = NULL;
	unsigned int maj, min;
	const char *how, *earlier = "none";
	struct statvfs vs;
	struct stat st;
	uint32_t blocks = 0, i, total = WT_BYTES / WT_BLOCK;
	int n, k, fd, rc = 1, on = 0;

	sys_path(root, sizeof(root), VOLROOT);
	if (ready(&maj, &min))
		return 1;
	n = mounts_of(maj, min, mnt, 4);
	for (k = 0; k < n; k++)
		on |= !strcmp(mnt[k], root);
	if (!on) {
		say("stop", "write test: the volume is not mounted on %s (stage 2's volume stage did not mount it)", root);
		return 1;
	}
	if (posix_memalign((void **)&b, WT_BLOCK, WT_BLOCK)) {
		say("stop", "write test: no memory");
		return 1;
	}
	snprintf(dir, sizeof(dir), "%s/%s", root, WT_DIR);
	snprintf(p, sizeof(p), "%s/%s", dir, WT_FILE);
	snprintf(q, sizeof(q), "%s.new", p);
	if (mkdir(dir, 0700) && errno != EEXIST) {
		say("stop", "write test: mkdir %s: %s", dir, strerror(errno));
		goto out;
	}
	if (lstat(dir, &st) || !S_ISDIR(st.st_mode)) {
		say("stop", "write test: %s is not a directory", dir);
		goto out;
	}
	/* An earlier run's pattern (an earlier boot's): read back before anything new is written */
	if (!lstat(p, &st)) {
		fd = S_ISREG(st.st_mode) ? wt_open_back(p, &how) : -1;
		if (fd < 0 || wt_verify(fd, b, st.st_size, NULL, &blocks)) {
			if (fd < 0)
				say("stop", "write test: the earlier pattern %s: %s", p, strerror(errno));
			say("stop", "write test: the earlier pattern does not read back intact: nothing new written");
			if (fd >= 0)
				close(fd);
			goto out;
		}
		close(fd);
		say("ok", "write test: the earlier pattern reads back intact (%u blocks, %s)", blocks, how);
		earlier = "intact";
	}
	unlink(q);
	if (statvfs(root, &vs) || (unsigned long long)vs.f_bavail * vs.f_frsize < WT_BYTES + (1u << 20)) {
		say("stop", "write test: less than %u MiB free on the volume", (WT_BYTES >> 20) + 1);
		goto out;
	}
	if (getrandom(nonce, sizeof(nonce), 0) != (ssize_t)sizeof(nonce)) {
		say("stop", "write test: no random nonce: %s", strerror(errno));
		goto out;
	}
	fd = open(q, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		say("stop", "write test: %s: %s", q, strerror(errno));
		goto out;
	}
	for (i = 0; i < total; i++) {
		wt_fill(b, nonce, i, total);
		if (write(fd, b, WT_BLOCK) != (ssize_t)WT_BLOCK) {
			say("stop", "write test: write block %u: %s", i, strerror(errno));
			close(fd);
			goto out;
		}
	}
	if (fsync(fd)) {
		say("stop", "write test: fsync: %s", strerror(errno));
		close(fd);
		goto out;
	}
	close(fd);
	if (rename(q, p) || fsync_dir(dir)) {
		say("stop", "write test: rename: %s", strerror(errno));
		goto out;
	}
	fd = wt_open_back(p, &how);
	if (fd < 0) {
		say("stop", "write test: open %s for the read back: %s", p, strerror(errno));
		goto out;
	}
	k = wt_verify(fd, b, (off_t)total * WT_BLOCK, nonce, &blocks);
	close(fd);
	if (k)
		goto out;
	say("ok", "write-test wrote=%u blocks=%u readback=%s mismatches=0 earlier=%s kept=%s/%s", WT_BYTES, total, how,
	    earlier, WT_DIR, WT_FILE);
	rc = 0;
out:
	free(b);
	return rc;
}

static int dm_remove(int ctl, const char *name)
{
	struct dm_ioctl io;

	memset(&io, 0, sizeof(io));
	io.version[0] = DM_VERSION_MAJOR;
	io.version[1] = 0;
	io.version[2] = 0;
	io.data_size = sizeof(io);
	io.data_start = sizeof(io);
	snprintf(io.name, sizeof(io.name), "%s", name);
	return ioctl(ctl, DM_DEV_REMOVE, &io) ? -errno : 0;
}

/*
 * The volume's filesystem through its mount @mnt: read-only if the kernel allows it (no file open for writing), else
 * frozen. Both leave the journal written out and the filesystem clean on the volume; frozen also holds every writer
 * until the reset. Returns how it was left: "read-only", "frozen" or "writable".
 */
static const char *hold_clean(const char *mnt)
{
	int fd, r;

	if (!mount(NULL, mnt, NULL, MS_REMOUNT | MS_RDONLY, NULL)) {
		say("info", "remounted %s read-only", mnt);
		return "read-only";
	}
	say("info", "remount %s read-only: %s; freezing it", mnt, strerror(errno));
	fd = open(mnt, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0) {
		say("info", "open %s: %s", mnt, strerror(errno));
		return "writable";
	}
	r = ioctl(fd, FIFREEZE, 0);
	if (r && errno == EBUSY) {	/* an earlier close on this boot froze it */
		say("info", "%s is frozen already", mnt);
		r = 0;
	} else if (r)
		say("info", "freeze %s: %s", mnt, strerror(errno));
	close(fd);
	if (r)
		return "writable";
	say("info", "%s frozen (its writers held)", mnt);
	return "frozen";
}

/*
 * Whether the volume was left clean is read back from the storage, never taken from what the steps before returned: a
 * read-only remount ends well even if the write that marks the filesystem clean failed, a filesystem that met an
 * error refuses both the remount and the freeze and can still be unmounted, and an earlier close may have done it all.
 */
static int do_close(void)
{
	char mnt[16][4096];
	unsigned int maj, min, m2, n2;
	int ro, n, i, fd, ctl, rc = 0, left = 0, held = 0, rw = 0, r;
	const char *how = "not mounted here";
	char words[WORDS], used = used_get(words, sizeof(words));
	struct super s = {0};
	size_t k;

	if (!dm_find(DM_NAME, &maj, &min, &ro)) {
		n = mounts_of(maj, min, mnt, 16);
		if (n < 0) {
			say("stop", "no mount table");
			return 1;
		}
		if (!n && used == 'S') {
			say("stop", "its set-up had not ended (%s), so nothing was closed; the next open does it again", words);
			return 1;
		}
		/*
		 * Read-only or frozen before the unmounts, and whatever they leave: umount takes the mounts of this mount
		 * namespace only. A service in its own keeps its copy of /var/lib when it has a mount below it (systemd's
		 * StateDirectory= under ProtectSystem=strict), and the filesystem then stays open with nothing here to
		 * reach it by. One filesystem under every mount: once read-only or frozen, all of them are.
		 */
		if (n) {
			fd = open(mnt[0], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
			how = hold_clean(mnt[0]);
			/* After it, so that the hold's own write-out counts too; what is held has nothing left to write */
			if (used != 'L' && data_lost(mnt[0], fd, min, words, sizeof(words)))
				used = 'L';
			if (fd >= 0)
				close(fd);
		}
		for (i = 0; i < n; i++) {
			if (!umount2(mnt[i], 0)) {
				say("ok", "unmounted %s", mnt[i]);
				continue;
			}
			say("info", "umount %s: %s", mnt[i], strerror(errno));
			left++;
		}
		if (dev_node(maj, min))
			return 1;	/* its stop line is said */
		/* An fsync of the device sends a cache flush down to the storage (SYNCHRONIZE CACHE) */
		fd = open(DEV, O_RDONLY | O_CLOEXEC);
		if (fd < 0 || fsync(fd)) {
			say("stop", "flush %s: %s; what was written last may be lost, its journal replays at the next open",
			    DEV, strerror(errno));
			rc = 1;
		} else {
			say("ok", "%s flushed", DEV);
		}
		if (fd >= 0)
			close(fd);
		r = super_read(&s);
		if (!n && !used) {
			say("idle", "not mounted in this boot (its filesystem: %s)", r ? strerror(-r) : super_words(&s));
			if (!rc)
				rc = RC_IDLE;
		} else if (r) {
			say("stop", "the superblock on %s: %s; it is checked at the next open", DEV, strerror(-r));
			rc = 1;
		} else if (!super_clean(&s)) {
			say("stop", "not clean: %s (%s); it is checked at the next open", super_words(&s), how);
			rc = 1;
		} else {
			say("ok", "the filesystem is clean on the storage (%s)", how);
			if (!rc && used != 'L')
				used_set('0', "");
		}
		rw = !strcmp(how, "writable");
		if (left && !rc)
			say("stop", "busy: %d mount(s) of %s left %s%s; its devices stay", left, DEV, how,
			    rw ? "" : " (filesystem clean)");
	} else if (!used) {
		say("idle", "not mounted in this boot: no %s device", DM_NAME);
		rc = RC_IDLE;
	} else if (used != '0') {
		say("stop", "no %s device, and the close that removed it did not leave the filesystem clean", DM_NAME);
		rc = 1;
	} else {
		say("info", "no %s device", DM_NAME);
	}
	if (used == 'L') {	/* the last stop line: it is the one that is recorded */
		say("stop", "%s", words);
		rc = 1;
	}
	if (left)
		return 1;
	ctl = open(DM_CONTROL, O_RDWR | O_CLOEXEC);
	if (ctl < 0) {
		say("info", "no %s: %s", DM_CONTROL, strerror(errno));
		return rc;
	}
	/* Only tidying from here on: what is on the storage is done with */
	for (k = 0; k < sizeof(dm_names) / sizeof(dm_names[0]); k++) {
		if (dm_find(dm_names[k], &m2, &n2, &ro))
			continue;
		i = dm_remove(ctl, dm_names[k]);
		if (i) {
			say("info", "remove %s: %s", dm_names[k], strerror(-i));
			held = 1;
		} else {
			say("ok", "removed %s", dm_names[k]);
		}
	}
	close(ctl);
	if (held && rw && !rc) {
		say("stop", "the filesystem may still be open and writable; its journal replays at the next open");
		rc = 1;
	}
	if (held)
		say("info", "devices stay: still held, as by another mount namespace");
	else if (!lstat(DEV, &(struct stat){0}))
		unlink(DEV);
	return rc;
}

/* --- self-test -------------------------------------------------------------------------------------------- */

static int selftest(void)
{
	static unsigned char b[8192];
	char mnt[4096], out[64];
	int fails = 0;

#define T(cond, what) do { if (!(cond)) { printf("selftest FAIL %s\n", what); fails++; } } while (0)
	T(cmdline_cold("a=1 oqvr_system=oqvr_sys1\n") && !cmdline_cold("a=1 xoqvr_system=1") && !cmdline_cold("quiet"),
	  "the command line's word");
	memset(b, 0, sizeof(b));
	T(probe(b, sizeof(b)) == C_ZERO, "zeros");
	b[EXT_MAGIC_OFF] = 0x53;
	b[EXT_MAGIC_OFF + 1] = 0xef;
	T(probe(b, sizeof(b)) == C_EXT, "ext magic");
	b[EXT_MAGIC_OFF + 1] = 0xee;
	T(probe(b, sizeof(b)) == C_OTHER, "near magic is other");
	memset(b, 0, sizeof(b));
	b[sizeof(b) - 1] = 1;
	T(probe(b, sizeof(b)) == C_OTHER, "one byte set at the end");
	T(probe(b, 100) == C_ZERO, "short zero buffer");
	memset(b, 0, sizeof(b));
	b[EXT_MAGIC_OFF] = 0x53;
	b[EXT_MAGIC_OFF + 1] = 0xef;
	{
		static unsigned char tail[SB_BLOCK];
		struct super s = {.ext = 1, .bytes = 1 << 26};

		memcpy(tail, FMT_BUSY, FMT_LEN);
		T(judge(C_EXT, &s, tail, 1 << 26) == C_EXT, "a filesystem as large as the volume: its last block is its own");
		s.bytes -= SB_BLOCK;
		T(judge(C_EXT, &s, tail, 1 << 26) == C_PART && judge(C_OTHER, &s, tail, 1 << 26) == C_PART &&
		  judge(C_ZERO, &s, tail, 1 << 26) == C_PART, "a format under way, whatever the start holds");
		memcpy(tail, FMT_DONE, FMT_LEN);
		T(judge(C_EXT, &s, tail, 1 << 26) == C_EXT, "formatted");
		T(judge(C_ZERO, &s, tail, 1 << 26) == C_OTHER, "a blank start on a formatted volume is damage");
		memset(tail, 0, FMT_LEN);
		T(judge(C_ZERO, &s, tail, 1 << 26) == C_ZERO, "a new volume");
	}
	{
		struct super s;

		b[1024 + 0x3a] = 1;
		super_parse(b, &s);
		T(super_clean(&s) && !strcmp(super_words(&s), "closed cleanly"), "a clean superblock");
		b[1024 + 0x60] = 4;
		super_parse(b, &s);
		T(!super_clean(&s) && strstr(super_words(&s), "not closed cleanly"), "a journal to replay is not clean");
		b[1024 + 0x3a] = 3;
		b[1024 + 0x194] = 2;
		super_parse(b, &s);
		T(!super_clean(&s) && strstr(super_words(&s), "errors recorded (2), its journal"), "recorded errors");
		b[1024 + 0x60] = 0;
		super_parse(b, &s);
		T(!super_clean(&s), "errors without a journal to replay are not clean");
		b[EXT_MAGIC_OFF] = 0;
		super_parse(b, &s);
		T(!s.ext && !super_clean(&s), "no superblock is not clean");
	}
	T(mountinfo_match("36 25 253:4 / /stage2/mnt rw,noatime shared:1 - ext4 /dev/mapper/qkx-vol rw\n", 253, 4,
			  mnt, sizeof(mnt)) && !strcmp(mnt, "/stage2/mnt"), "mountinfo match");
	T(!mountinfo_match("36 25 253:40 / /x rw - ext4 a rw\n", 253, 4, mnt, sizeof(mnt)), "other minor");
	T(!mountinfo_match("36 25 8:4 / /x rw - ext4 a rw\n", 253, 4, mnt, sizeof(mnt)), "other major");
	T(mountinfo_match("1 2 253:4 / /a\\040b\\134c rw - ext4 a rw\n", 253, 4, mnt, sizeof(mnt)) &&
	  !strcmp(mnt, "/a b\\c"), "escaped mount point");
	T(!mountinfo_match("garbage\n", 253, 4, mnt, sizeof(mnt)), "garbage line");
	volume_line("state done; keys wiped\nvolume read-write qkx-vol, 6144 groups\n", out, sizeof(out));
	T(!strcmp(out, "read-write qkx-vol, 6144 groups") && volume_rw(out), "status read-write");
	volume_line("state done; keys wiped\nvolume read-only: no UFS write allowlist (-95)\n", out, sizeof(out));
	T(!volume_rw(out) && !strncmp(out, "read-only:", 10), "status read-only");
	volume_line("state done; keys wiped\nvolume refused: allowlist set, qkx-vol (-12)\n", out, sizeof(out));
	T(!volume_rw(out), "status refused naming qkx-vol");
	volume_line("state done; keys wiped\n", out, sizeof(out));
	T(!*out && !volume_rw(out), "no volume line");
	volume_line("volume none", out, sizeof(out));
	T(!strcmp(out, "none") && !volume_rw(out), "volume none, no newline");
	T(layout_parse("oqvr-volume layout 1\n") == 1, "layout 1");
	T(layout_parse("oqvr-volume layout 7") == 7, "layout 7, no newline");
	T(layout_parse("oqvr-volume layout 0\n") < 0, "layout 0 is not one");
	T(layout_parse("oqvr-volume layout 1 x\n") < 0, "a stamp with more after it");
	T(layout_parse("") < 0 && layout_parse("layout 1\n") < 0, "not a stamp");
	{
		static unsigned char p[WT_BLOCK], q[WT_BLOCK];
		unsigned char n1[16] = {1, 2, 3}, n2[16] = {1, 2, 4};

		wt_fill(p, n1, 5, 4096);
		T(!memcmp(p, WT_MAGIC, 8) && !wt_check(p, n1, 5, 4096), "pattern block checks as itself");
		T(wt_check(p, n1, 6, 4096) && wt_check(p, n1, 5, 4095) && wt_check(p, n2, 5, 4096),
		  "pattern block differs for another index, total or run");
		wt_fill(q, n1, 6, 4096);
		T(memcmp(p + 32, q + 32, WT_BLOCK - 32), "two blocks' streams differ");
		p[WT_BLOCK - 1] ^= 1;
		T(wt_check(p, n1, 5, 4096), "one flipped bit is a mismatch");
	}
#undef T
	printf("selftest %s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
	return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc == 2 && !strcmp(argv[1], "--selftest"))
		return selftest();
	if (getenv("OQVR_TEST_ROOT")) {
		const char *r = getenv("OQVR_TEST_ROOT");
		char m[600];
		struct stat st;

		snprintf(m, sizeof(m), "%s/OQVR_TEST_ROOT", r);
		if (r[0] != '/' || strlen(r) >= sizeof(troot) || lstat(m, &st) || !S_ISREG(st.st_mode)) {
			fprintf(stderr, "oqvr-rwvol: OQVR_TEST_ROOT has no marker file\n");
			return 2;
		}
		strcpy(troot, r);
	}
	if (geteuid() != 0) {
		say("stop", "not root");
		return end(1);
	}
	if (argc == 2 && !strcmp(argv[1], "status"))
		return end(status());
	if (argc == 3 && !strcmp(argv[1], "open"))
		return end(do_open(argv[2]));
	if (argc == 2 && !strcmp(argv[1], "repair"))
		return end(do_repair());
	if (argc == 3 && !strcmp(argv[1], "format") && !strcmp(argv[2], "erase"))
		return end(do_format());
	if (argc == 2 && !strcmp(argv[1], "close"))
		return end(do_close());
	if (argc == 2 && !strcmp(argv[1], "system"))
		return end(do_system());
	if (argc == 2 && !strcmp(argv[1], "write-test"))
		return end(do_write_test());
	fprintf(stderr, "usage: oqvr-rwvol status | open DIR | system | write-test | repair | format erase | close | "
		"--selftest\n");
	return 2;
}
