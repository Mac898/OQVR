// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * SteamVR writes what its compositor and its clients do, step by step, to the kernel's trace marker. This kernel has
 * none. Loaded with LD_PRELOAD (oqvr-steamvr, OQVR_STEAMVR_MARKERS=on; off by default), this library lets a program
 * open the marker's path all the same and keeps what it writes there, with the time and the thread, in a file in
 * OQVR_MARKER_DIR: PROGRAM.PID.markers, in RAM. No other file, path or call is touched.
 *
 * It never makes the program wait: a line is a copy into mapped memory, without a system call or a lock. A full file
 * takes no more lines and counts them (dropped). A program that writes to the marker by another way than write()
 * leaves a file without lines; one that never opens it leaves none.
 *
 * OQVR_MARKER_DIR/markers.txt has a line for each program: "loaded in PROGRAM PID" when the library is in it, and
 * "opened by PROGRAM PID" when its marker's file is there. Without the second nothing of that program is kept.
 *
 * The file: struct head, then `used` (at most `slots`) records of struct line, little endian.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define SLOTS (256 * 1024) // 32 MB, taken page by page as it fills
#define MAX_FD 4096

struct head {
	char magic[8]; // "OQVRMK1"
	uint32_t line_size, slots;
	_Atomic uint64_t used; // lines written or dropped
	char pad[40];
};

struct line {
	int64_t ns; // CLOCK_MONOTONIC; 0: not finished
	uint32_t tid, len; // len: of the whole text, which may be longer than what is kept
	char text[112];
};

static struct head *file;
static struct line *lines;
static atomic_bool ours[MAX_FD];
static pthread_once_t once = PTHREAD_ONCE_INIT;

static int (*next_open)(const char *, int, ...);
static int (*next_open64)(const char *, int, ...);
static int (*next_openat)(int, const char *, int, ...);
static int (*next_openat64)(int, const char *, int, ...);
static ssize_t (*next_write)(int, const void *, size_t);
static int (*next_close)(int);

static void say(const char *what)
{
	const char *dir = getenv("OQVR_MARKER_DIR");
	char path[512], line[256];
	if (!dir || snprintf(path, sizeof(path), "%s/markers.txt", dir) >= (int)sizeof(path))
		return;
	int fd = (int)syscall(SYS_openat, AT_FDCWD, path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd < 0)
		return;
	int n = snprintf(line, sizeof(line), "oqvr-marker: %s %s %d\n", what, program_invocation_short_name, getpid());
	if (n > 0 && n < (int)sizeof(line))
		syscall(SYS_write, fd, line, (size_t)n);
	syscall(SYS_close, fd);
}

static void find(void)
{
	*(void **)&next_open = dlsym(RTLD_NEXT, "open");
	*(void **)&next_open64 = dlsym(RTLD_NEXT, "open64");
	*(void **)&next_openat = dlsym(RTLD_NEXT, "openat");
	*(void **)&next_openat64 = dlsym(RTLD_NEXT, "openat64");
	*(void **)&next_write = dlsym(RTLD_NEXT, "write");
	*(void **)&next_close = dlsym(RTLD_NEXT, "close");
}

__attribute__((constructor)) static void loaded(void)
{
	const int e = errno;
	find();
	say("loaded in");
	errno = e;
}

static void make_file(void)
{
	const char *dir = getenv("OQVR_MARKER_DIR");
	char path[512];
	const size_t size = sizeof(struct head) + (size_t)SLOTS * sizeof(struct line);
	if (!dir || snprintf(path, sizeof(path), "%s/%s.%d.markers", dir, program_invocation_short_name, getpid()) >= (int)sizeof(path))
		return;
	int fd = (int)syscall(SYS_openat, AT_FDCWD, path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0)
		return;
	void *p = ftruncate(fd, (off_t)size) ? MAP_FAILED : mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	syscall(SYS_close, fd);
	if (p == MAP_FAILED)
		return;
	file = p;
	lines = (struct line *)(file + 1);
	file->line_size = sizeof(struct line);
	file->slots = SLOTS;
	memcpy(file->magic, "OQVRMK1", 8);
	say("opened by");
}

// The marker's path opened for writing: a descriptor of /dev/null, whose writes are kept. -1: not the marker, or no file.
static int marker(const char *path, int flags)
{
	if (!path || path[0] != '/' || (flags & O_ACCMODE) == O_RDONLY ||
		(strcmp(path, "/sys/kernel/debug/tracing/trace_marker") && strcmp(path, "/sys/kernel/tracing/trace_marker")))
		return -1;
	pthread_once(&once, make_file);
	if (!file)
		return -1;
	int fd = (int)syscall(SYS_openat, AT_FDCWD, "/dev/null", O_WRONLY | (flags & O_CLOEXEC), 0);
	if (fd >= MAX_FD) {
		syscall(SYS_close, fd);
		return -1;
	}
	if (fd >= 0)
		atomic_store(&ours[fd], true);
	return fd;
}

#define MODE(flags, mode) \
	mode_t mode = 0; \
	if ((flags) & (O_CREAT | __O_TMPFILE)) { \
		va_list ap; \
		va_start(ap, flags); \
		mode = va_arg(ap, mode_t); \
		va_end(ap); \
	}

#define NEXT(f) \
	if (!f) \
		find()

int open(const char *path, int flags, ...)
{
	MODE(flags, mode)
	int fd = marker(path, flags);
	NEXT(next_open);
	return fd >= 0 ? fd : next_open(path, flags, mode);
}

int open64(const char *path, int flags, ...)
{
	MODE(flags, mode)
	int fd = marker(path, flags);
	NEXT(next_open64);
	return fd >= 0 ? fd : next_open64(path, flags, mode);
}

int openat(int dir, const char *path, int flags, ...)
{
	MODE(flags, mode)
	int fd = marker(path, flags);
	NEXT(next_openat);
	return fd >= 0 ? fd : next_openat(dir, path, flags, mode);
}

int openat64(int dir, const char *path, int flags, ...)
{
	MODE(flags, mode)
	int fd = marker(path, flags);
	NEXT(next_openat64);
	return fd >= 0 ? fd : next_openat64(dir, path, flags, mode);
}

ssize_t write(int fd, const void *buf, size_t n)
{
	if (fd < 0 || fd >= MAX_FD || !atomic_load_explicit(&ours[fd], memory_order_relaxed)) {
		NEXT(next_write);
		return next_write(fd, buf, n);
	}
	static __thread uint32_t tid;
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	const uint64_t i = atomic_fetch_add(&file->used, 1);
	if (i < SLOTS) {
		struct line *l = &lines[i];
		if (!tid)
			tid = (uint32_t)syscall(SYS_gettid);
		l->tid = tid;
		l->len = (uint32_t)n;
		memcpy(l->text, buf, n < sizeof(l->text) ? n : sizeof(l->text));
		atomic_thread_fence(memory_order_release);
		l->ns = t.tv_sec * 1000000000LL + t.tv_nsec;
	}
	return (ssize_t)n;
}

int close(int fd)
{
	if (fd >= 0 && fd < MAX_FD)
		atomic_store(&ours[fd], false);
	NEXT(next_close);
	return next_close(fd);
}
