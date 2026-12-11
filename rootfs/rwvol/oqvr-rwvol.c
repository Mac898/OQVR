// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-rwvol: the app's read-write volume on Linux, as the kernel's userdata handoff left it.
 *
 *   oqvr-rwvol status          the handoff's volume line, the device, whether it is mounted, what it holds
 *   oqvr-rwvol open DIR        make ext4 on a new (all-zero) volume, or check an existing one with e2fsck -p,
 *                              then mount it on DIR; the first mount of a boot always follows one of the two
 *   oqvr-rwvol repair          e2fsck -f -y on the unmounted volume (after open refused a check)
 *   oqvr-rwvol format erase    new ext4 over whatever the unmounted volume holds (its contents are lost)
 *   oqvr-rwvol close           unmount it everywhere, flush the device's cache, remove its device-mapper devices
 *   oqvr-rwvol --selftest      the pure parts (content probe, mount table parsing, the handoff's status line)
 *
 * The one block device this program opens, formats, checks or mounts is DEV (/dev/mapper/qkx-vol): the linear
 * device the handoff makes over the volume's decrypted data blocks once every canary matched and the storage
 * driver's write list holds exactly those blocks. The node is made here if devtmpfs has none (its numbers from the
 * dm device whose name is qkx-vol in sysfs), and an existing node with other numbers is refused. No other device
 * path, partition or disk is ever named; the remaining device-mapper devices are removed by name only.
 *
 * open and close run e2fsprogs' mke2fs and e2fsck from LIBEXEC (not on PATH; the image keeps no other mkfs or fsck),
 * always with DEV as the device: `mke2fs -q -t ext4 -E nodiscard -L oqvr-vol` and `e2fsck -p` / `-f -y`. Mount
 * options: MNT_FLAGS and MNT_DATA (no discard, barriers on, ordered data, read-only on errors). The mkfs, fsck and
 * mount steps need the image's root (LIBEXEC); status and close are static and run from anywhere, so the init can
 * call close on its way back to Android.
 *
 * Output: `OQVR_RWVOL info|ok|stop TEXT` lines and last `OQVR_RWVOL_END RC` (0 = done).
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
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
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
#define PROBE_BYTES	(1u << 20)
#define EXT_MAGIC_OFF	(1024 + 56)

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

enum content { C_ZERO, C_EXT, C_OTHER };

/* What the first bytes of the device hold: all zero (a new volume), an ext2/3/4 superblock, or anything else */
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

static int mkfs(int force)
{
	char *const a[] = {MKE2FS, "-q", "-t", "ext4", "-E", "nodiscard", "-L", "oqvr-vol", DEV, NULL};
	char *const af[] = {MKE2FS, "-q", "-F", "-t", "ext4", "-E", "nodiscard", "-L", "oqvr-vol", DEV, NULL};
	int rc = run(force ? af : a);

	if (rc) {
		say("stop", "mke2fs exit %d", rc);
		return -1;
	}
	say("ok", "new ext4 on %s", DEV);
	return 0;
}

/* e2fsck -p (preen) or -f -y (repair). 0 clean or fixed; -1 errors left. */
static int fsck(int repair)
{
	char *const p[] = {E2FSCK, "-p", DEV, NULL};
	char *const y[] = {E2FSCK, "-f", "-y", DEV, NULL};
	int rc = run(repair ? y : p);

	if (rc >= 0 && rc <= 3) {
		say("ok", "e2fsck%s exit %d (%s)", repair ? " -f -y" : " -p", rc, rc ? "errors fixed" : "clean");
		return 0;
	}
	say("stop", "e2fsck%s exit %d: errors left%s", repair ? " -f -y" : " -p", rc,
	    repair ? "" : "; `oqvr-rwvol repair` checks and fixes it");
	return -1;
}

static int probe_dev(enum content *c)
{
	unsigned char *b = malloc(PROBE_BYTES);
	size_t got = 0;
	ssize_t n;
	int fd;

	if (!b)
		return -1;
	fd = open(DEV, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		say("stop", "open %s: %s", DEV, strerror(errno));
		free(b);
		return -1;
	}
	while (got < PROBE_BYTES) {
		n = pread(fd, b + got, PROBE_BYTES - got, got);
		if (n <= 0)
			break;
		got += n;
	}
	close(fd);
	if (got < PROBE_BYTES) {
		say("stop", "read %s: %s", DEV, n < 0 ? strerror(errno) : "short");
		free(b);
		return -1;
	}
	*c = probe(b, got);
	free(b);
	return 0;
}

/* The checks every verb but close needs: the handoff made qkx-vol read-write, its node is DEV */
static int ready(unsigned int *maj, unsigned int *min)
{
	char st[4096], line[512];
	int ro;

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
	if (n <= 0 && !dev_node(maj, min) && !probe_dev(&c))
		say("info", "holds %s", c == C_ZERO ? "nothing yet (all zero)" : c == C_EXT ? "an ext2/3/4 filesystem" :
		    "unknown data");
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

static int do_open(const char *dir)
{
	unsigned int maj, min;
	enum content c;
	struct stat st;

	if (dir[0] != '/' || lstat(dir, &st) || !S_ISDIR(st.st_mode)) {
		say("stop", "%s is not a directory (an absolute path)", dir);
		return 1;
	}
	if (need_libexec() || ready(&maj, &min) || not_mounted(maj, min) || probe_dev(&c))
		return 1;
	if (c == C_OTHER) {
		say("stop", "%s holds neither a filesystem nor zeros; not mounted (`oqvr-rwvol format erase` makes a "
		    "new one, its contents are lost)", DEV);
		return 1;
	}
	if (c == C_ZERO ? mkfs(0) : fsck(0))
		return 1;
	if (mount(DEV, dir, "ext4", MNT_FLAGS, MNT_DATA)) {
		say("stop", "mount on %s: %s", dir, strerror(errno));
		return 1;
	}
	say("ok", "%s mounted on %s (ext4, %s)", DEV, dir, MNT_DATA);
	return 0;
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
	return fsck(1) ? 1 : 0;
}

static int do_format(void)
{
	unsigned int maj, min;

	if (need_libexec() || ready(&maj, &min) || not_mounted(maj, min))
		return 1;
	return mkfs(1) ? 1 : 0;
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

static int do_close(void)
{
	char mnt[16][4096];
	unsigned int maj, min, m2, n2;
	int ro, n, i, fd, ctl, rc = 0, left = 0;
	size_t k;

	if (!dm_find(DM_NAME, &maj, &min, &ro)) {
		n = mounts_of(maj, min, mnt, 16);
		if (n < 0) {
			say("stop", "no mount table");
			return 1;
		}
		for (i = 0; i < n; i++) {
			if (!umount2(mnt[i], 0)) {
				say("ok", "unmounted %s", mnt[i]);
				continue;
			}
			say("info", "umount %s: %s; remounting it read-only", mnt[i], strerror(errno));
			if (mount(NULL, mnt[i], NULL, MS_REMOUNT | MS_RDONLY, NULL))
				say("info", "remount %s read-only: %s", mnt[i], strerror(errno));
			left++;
		}
		/* An fsync of the device sends a cache flush down to the storage (SYNCHRONIZE CACHE) */
		if (!dev_node(maj, min)) {
			fd = open(DEV, O_RDONLY | O_CLOEXEC);
			if (fd < 0 || fsync(fd)) {
				say("info", "flush %s: %s", DEV, strerror(errno));
				rc = 1;
			} else {
				say("ok", "%s flushed", DEV);
			}
			if (fd >= 0)
				close(fd);
		}
		if (left)
			say("stop", "%d mount(s) of %s still there; its devices stay", left, DEV);
	} else {
		say("info", "no %s device", DM_NAME);
	}
	if (left)
		return 1;
	ctl = open(DM_CONTROL, O_RDWR | O_CLOEXEC);
	if (ctl < 0) {
		say("info", "no %s: %s", DM_CONTROL, strerror(errno));
		return rc;
	}
	for (k = 0; k < sizeof(dm_names) / sizeof(dm_names[0]); k++) {
		if (dm_find(dm_names[k], &m2, &n2, &ro))
			continue;
		i = dm_remove(ctl, dm_names[k]);
		if (i) {
			say("info", "remove %s: %s", dm_names[k], strerror(-i));
			rc = 1;
		} else {
			say("ok", "removed %s", dm_names[k]);
		}
	}
	close(ctl);
	if (!rc && !lstat(DEV, &(struct stat){0}))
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
#undef T
	printf("selftest %s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
	return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc == 2 && !strcmp(argv[1], "--selftest"))
		return selftest();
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
	fprintf(stderr, "usage: oqvr-rwvol status | open DIR | repair | format erase | close | --selftest\n");
	return 2;
}
