// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * test-fake.so: an LD_PRELOAD stand-in for the system under oqvr-rwvol in its host test (test.sh). Nothing here
 * reaches a real device, mount or device-mapper table:
 *
 *   paths     /sys/..., /proc/self/mountinfo, /dev/mapper[/...] and /usr/libexec/oqvr-rwvol[/...] are read and
 *             written under OQVR_FAKE_ROOT; every other path is the host's own (/dev/null, the mount point)
 *   nodes     a block node is a regular file with a NAME.rdev file beside it ("MAJ:MIN"); lstat reports it as a
 *             block device. mknod makes it as a hard link to OQVR_FAKE_ROOT/backing/MAJ_MIN, the volume's loop file
 *   mount     recorded and added to the fake mountinfo (umount2 takes it out; OQVR_FAKE_BUSY=DIR fails it EBUSY)
 *   dm        DM_DEV_REMOVE removes the fake sysfs entry of that name (OQVR_FAKE_DM_BUSY=NAME fails it EBUSY)
 *   exec      the e2fsprogs in /usr/libexec/oqvr-rwvol run from OQVR_FAKE_E2 (the host's), the volume's node in
 *             their arguments replaced by its loop file
 *   geteuid   0, or OQVR_FAKE_UID
 *
 * Every operation that would change the system, and every open of a /dev path, is one line in OQVR_FAKE_LOG, with
 * the paths as the program named them: `open PATH`, `mknod PATH MAJ:MIN`, `unlink PATH`, `exec NAME ARGS...`,
 * `mount SRC DIR TYPE FLAGS DATA`, `remount-ro DIR`, `umount DIR`, `flush PATH`, `dm-remove NAME`.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define REAL(name) static __typeof__(name) *real_##name; if (!real_##name) real_##name = dlsym(RTLD_NEXT, #name)

static const char *const prefixes[] = {"/sys", "/proc/self/mountinfo", "/dev/mapper", "/usr/libexec/oqvr-rwvol"};
static char fd_dev[64][64];	/* the volume node an fd was opened as (any mapper node but control), or "" */

static void op(const char *fmt, ...)
{
	const char *p = getenv("OQVR_FAKE_LOG");
	va_list ap;
	FILE *f;

	REAL(fopen);
	if (!p || !(f = real_fopen(p, "a")))
		return;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
	fclose(f);
}

/* @path under the fake root if it is one of the faked trees, else @path itself */
static const char *map(const char *path, char *buf, size_t len)
{
	const char *root = getenv("OQVR_FAKE_ROOT");
	size_t i, n;

	if (!root || !path || path[0] != '/')
		return path;
	for (i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
		n = strlen(prefixes[i]);
		if (!strncmp(path, prefixes[i], n) && (path[n] == 0 || path[n] == '/')) {
			snprintf(buf, len, "%s%s", root, path);
			return buf;
		}
	}
	return path;
}

static int read_rdev(const char *mapped, dev_t *rdev)
{
	char p[4200];
	unsigned int a, b;
	FILE *f;
	int ok;

	REAL(fopen);
	snprintf(p, sizeof(p), "%s.rdev", mapped);
	f = real_fopen(p, "r");
	if (!f)
		return -1;
	ok = fscanf(f, "%u:%u", &a, &b) == 2;
	fclose(f);
	if (!ok)
		return -1;
	*rdev = makedev(a, b);
	return 0;
}

uid_t geteuid(void)
{
	const char *u = getenv("OQVR_FAKE_UID");

	return u ? (uid_t)atoi(u) : 0;
}

int open(const char *path, int flags, ...)
{
	char buf[4096];
	mode_t mode = 0;
	va_list ap;
	int fd;

	REAL(open);
	if (flags & (O_CREAT | O_TMPFILE)) {
		va_start(ap, flags);
		mode = va_arg(ap, mode_t);
		va_end(ap);
	}
	if (!strncmp(path, "/dev/", 5))
		op("open %s", path);
	fd = real_open(map(path, buf, sizeof(buf)), flags, mode);
	if (fd >= 0 && fd < 64)
		snprintf(fd_dev[fd], sizeof(fd_dev[fd]), "%s",
			 !strncmp(path, "/dev/mapper/", 12) && strcmp(path, "/dev/mapper/control") ? path : "");
	return fd;
}

FILE *fopen(const char *path, const char *mode)
{
	char buf[4096];

	REAL(fopen);
	return real_fopen(map(path, buf, sizeof(buf)), mode);
}

DIR *opendir(const char *path)
{
	char buf[4096];

	REAL(opendir);
	return real_opendir(map(path, buf, sizeof(buf)));
}

int access(const char *path, int mode)
{
	char buf[4096];

	REAL(access);
	return real_access(map(path, buf, sizeof(buf)), mode);
}

int lstat(const char *path, struct stat *st)
{
	char buf[4096];
	const char *m = map(path, buf, sizeof(buf));
	dev_t rdev;
	int r;

	REAL(lstat);
	r = real_lstat(m, st);
	if (!r && m != path && S_ISREG(st->st_mode) && !read_rdev(m, &rdev)) {
		st->st_mode = S_IFBLK | (st->st_mode & 07777);
		st->st_rdev = rdev;
	}
	return r;
}

int mkdir(const char *path, mode_t mode)
{
	char buf[4096];

	REAL(mkdir);
	return real_mkdir(map(path, buf, sizeof(buf)), mode);
}

int mknod(const char *path, mode_t mode, dev_t dev)
{
	char buf[4096], back[4200], side[4200];
	const char *m = map(path, buf, sizeof(buf));
	FILE *f;

	REAL(fopen);
	op("mknod %s %u:%u", path, major(dev), minor(dev));
	if (m == path || !S_ISBLK(mode)) {
		errno = EPERM;
		return -1;
	}
	snprintf(back, sizeof(back), "%s/backing/%u_%u", getenv("OQVR_FAKE_ROOT"), major(dev), minor(dev));
	if (link(back, m))
		return -1;
	snprintf(side, sizeof(side), "%s.rdev", m);
	f = real_fopen(side, "w");
	if (!f)
		return -1;
	fprintf(f, "%u:%u\n", major(dev), minor(dev));
	fclose(f);
	return 0;
}

int unlink(const char *path)
{
	char buf[4096], side[4200];
	const char *m = map(path, buf, sizeof(buf));

	REAL(unlink);
	op("unlink %s", path);
	if (m != path) {
		snprintf(side, sizeof(side), "%s.rdev", m);
		real_unlink(side);
	}
	return real_unlink(m);
}

int fsync(int fd)
{
	REAL(fsync);
	if (fd >= 0 && fd < 64 && fd_dev[fd][0])
		op("flush %s", fd_dev[fd]);
	return real_fsync(fd);
}

/* The fake mountinfo without the newest line whose mount point is @dir */
static void mountinfo_drop(const char *dir)
{
	char p[4096], point[4096], all[64][8192];
	int n = 0, i, last = -1;
	FILE *f;

	REAL(fopen);
	snprintf(p, sizeof(p), "%s/proc/self/mountinfo", getenv("OQVR_FAKE_ROOT"));
	f = real_fopen(p, "r");
	if (!f)
		return;
	while (n < 64 && fgets(all[n], sizeof(all[n]), f)) {
		if (sscanf(all[n], "%*u %*u %*s %*s %4095s", point) == 1 && !strcmp(point, dir))
			last = n;
		n++;
	}
	fclose(f);
	f = real_fopen(p, "w");
	if (!f)
		return;
	for (i = 0; i < n; i++)
		if (i != last)
			fputs(all[i], f);
	fclose(f);
}

int mount(const char *src, const char *dir, const char *type, unsigned long flags, const void *data)
{
	char buf[4096], p[4096];
	dev_t rdev;
	FILE *f;

	REAL(fopen);
	if (flags & MS_REMOUNT) {
		op("remount-%s %s", flags & MS_RDONLY ? "ro" : "rw", dir);
		return 0;
	}
	op("mount %s %s %s %#lx %s", src, dir, type, flags, data ? (const char *)data : "-");
	if (getenv("OQVR_FAKE_MOUNT_FAIL")) {
		errno = EINVAL;
		return -1;
	}
	if (read_rdev(map(src, buf, sizeof(buf)), &rdev)) {
		errno = ENOTBLK;
		return -1;
	}
	snprintf(p, sizeof(p), "%s/proc/self/mountinfo", getenv("OQVR_FAKE_ROOT"));
	f = real_fopen(p, "a");
	if (!f)
		return -1;
	fprintf(f, "90 1 %u:%u / %s rw,noatime - %s %s rw\n", major(rdev), minor(rdev), dir, type, src);
	fclose(f);
	return 0;
}

int umount2(const char *dir, int flags)
{
	const char *busy = getenv("OQVR_FAKE_BUSY");

	(void)flags;
	op("umount %s", dir);
	if (busy && !strcmp(busy, dir)) {
		errno = EBUSY;
		return -1;
	}
	mountinfo_drop(dir);
	return 0;
}

/* Remove the fake sysfs entry of the dm device @name (its dm/name, dev and ro files and directories) */
static int dm_drop(const char *name)
{
	char p[4096], v[256];
	struct dirent *e;
	DIR *d;
	FILE *f;
	int found = -1;

	REAL(opendir);
	REAL(fopen);
	snprintf(p, sizeof(p), "%s/sys/block", getenv("OQVR_FAKE_ROOT"));
	d = real_opendir(p);
	if (!d)
		return -1;
	while ((e = readdir(d))) {
		if (strncmp(e->d_name, "dm-", 3))
			continue;
		snprintf(p, sizeof(p), "%s/sys/block/%s/dm/name", getenv("OQVR_FAKE_ROOT"), e->d_name);
		f = real_fopen(p, "r");
		if (!f)
			continue;
		v[0] = 0;
		if (!fgets(v, sizeof(v), f))
			v[0] = 0;
		fclose(f);
		v[strcspn(v, "\n")] = 0;
		if (strcmp(v, name))
			continue;
		remove(p);
		snprintf(p, sizeof(p), "%s/sys/block/%s/dm", getenv("OQVR_FAKE_ROOT"), e->d_name);
		rmdir(p);
		snprintf(p, sizeof(p), "%s/sys/block/%s/dev", getenv("OQVR_FAKE_ROOT"), e->d_name);
		remove(p);
		snprintf(p, sizeof(p), "%s/sys/block/%s/ro", getenv("OQVR_FAKE_ROOT"), e->d_name);
		remove(p);
		snprintf(p, sizeof(p), "%s/sys/block/%s", getenv("OQVR_FAKE_ROOT"), e->d_name);
		rmdir(p);
		found = 0;
		break;
	}
	closedir(d);
	return found;
}

int ioctl(int fd, unsigned long req, ...)
{
	const char *busy = getenv("OQVR_FAKE_DM_BUSY");
	struct dm_ioctl *io;
	va_list ap;
	void *arg;

	REAL(ioctl);
	va_start(ap, req);
	arg = va_arg(ap, void *);
	va_end(ap);
	if (req != DM_DEV_REMOVE)
		return real_ioctl(fd, req, arg);
	io = arg;
	op("dm-remove %s", io->name);
	if (busy && !strcmp(busy, io->name)) {
		errno = EBUSY;
		return -1;
	}
	if (dm_drop(io->name)) {
		errno = ENXIO;
		return -1;
	}
	return 0;
}

int execve(const char *path, char *const argv[], char *const envp[])
{
	const char *lx = "/usr/libexec/oqvr-rwvol/";
	const char *e2 = getenv("OQVR_FAKE_E2");
	char buf[4096], line[4096], prog[4096];
	char *args[32];
	int i;

	REAL(execve);
	if (strncmp(path, lx, strlen(lx)) || !e2)
		return real_execve(path, argv, envp);
	snprintf(line, sizeof(line), "exec %s", path + strlen(lx));
	for (i = 0; argv[i] && i < 31; i++) {
		if (i)
			snprintf(line + strlen(line), sizeof(line) - strlen(line), " %s", argv[i]);
		args[i] = !strncmp(argv[i], "/dev/mapper/", 12) ? strdup(map(argv[i], buf, sizeof(buf))) : argv[i];
	}
	args[i] = NULL;
	op("%s", line);
	snprintf(prog, sizeof(prog), "%s/%s", e2, path + strlen(lx));
	args[0] = prog;
	return real_execve(prog, args, envp);
}
