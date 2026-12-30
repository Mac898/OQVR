// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Reading and writing a storage unit. unit_open is the only place that opens one, unit_write the only one that writes.
 *
 * Built with -DSTORE_TEST the program can be cut off at a write, for the tests:
 *   OQVR_STORE_CUT=N    end at the N-th write, before it; with OQVR_STORE_TEAR=1 after half of it
 *   OQVR_STORE_FLIP=N   change one bit of the N-th write
 */
#define _GNU_SOURCE
#include "store.h"
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static bool wrote;

void die(const char *fmt, ...)
{
	va_list ap;

	fflush(stdout);
	fputs(wrote ? "stopped: " : "refused: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	exit(wrote ? 2 : 1);
}

void say(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
}

void *xmalloc(size_t n)
{
	void *p = malloc(n);

	if (!p)
		die("no memory for %zu bytes", n);
	return p;
}

/*
 * A program started with stdin, stdout or stderr closed gets that number for the first file it opens, and its messages
 * then go into that file: into the storage. So the three are open before anything else is.
 */
void std_open(void)
{
	for (int i = 0; i < 3; i++)
		if (fcntl(i, F_GETFD) < 0 && open("/dev/null", O_RDWR) != i)
			_exit(1);
}

/*
 * Regular files only. A block device is refused before it is opened, and again by what was opened: this program has
 * never run on a headset, and on a PC a wrong path would be the PC's own disk.
 */
void unit_open(struct unit *u, int no, const char *path, bool write)
{
	struct stat st, now;

	if (stat(path, &st))
		die("%s: %s", path, strerror(errno));
	if (!S_ISREG(st.st_mode))
		die("%s is %s; this version works on image files only", path,
		    S_ISBLK(st.st_mode) ? "a block device" : "not a file");
	memset(u, 0, sizeof(*u));
	u->no = no;
	u->fd = open(path, (write ? O_RDWR : O_RDONLY) | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
	if (u->fd < 0)
		die("%s: %s", path, strerror(errno));
	if (u->fd < 3) {
		close(u->fd);		/* first: the message could go into it */
		die("stdin, stdout or stderr was closed");
	}
	if (fstat(u->fd, &now) || !S_ISREG(now.st_mode) || now.st_dev != st.st_dev || now.st_ino != st.st_ino)
		die("%s changed while it was opened", path);
	if (now.st_size % BLOCK || now.st_size < 64 * (off_t)BLOCK)
		die("%s has %lld bytes, no whole storage unit", path, (long long)now.st_size);
	/* two writers would each verify the other's half-done work */
	if (write && flock(u->fd, LOCK_EX | LOCK_NB))
		die("%s is in use by another run", path);
	u->blocks = (uint64_t)now.st_size / BLOCK;
}

static void bounds(const struct unit *u, uint64_t block, uint64_t count)
{
	if (block > u->blocks || count > u->blocks - block)
		die("blocks %llu+%llu lie outside unit %d (%llu blocks)", U(block), U(count), u->no, U(u->blocks));
}

void unit_read(const struct unit *u, uint64_t block, void *buf, uint64_t count)
{
	uint64_t done = 0, n = count * BLOCK;

	bounds(u, block, count);
	if (u->fd < 0) {
		uint8_t *b = buf;

		for (; count; count--, block++, b += BLOCK) {
			if (block < u->n_head)
				memcpy(b, u->head + block * BLOCK, BLOCK);
			else if (block >= u->blocks - u->n_tail)
				memcpy(b, u->tail + (block - (u->blocks - u->n_tail)) * BLOCK, BLOCK);
			else
				memset(b, 0, BLOCK);
		}
		return;
	}
	while (done < n) {
		ssize_t r = pread(u->fd, (uint8_t *)buf + done, n - done, (off_t)(block * BLOCK + done));

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			die("unit %d, block %llu cannot be read: %s", u->no, U(block + done / BLOCK),
			    r ? strerror(errno) : "it ends there");
		done += (uint64_t)r;
	}
}

static void put(const struct unit *u, uint64_t at, const uint8_t *buf, uint64_t n)
{
	while (n) {
		ssize_t r = pwrite(u->fd, buf, n, (off_t)at);

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			die("unit %d, block %llu cannot be written: %s", u->no, U(at / BLOCK), strerror(errno));
		buf += r;
		at += (uint64_t)r;
		n -= (uint64_t)r;
	}
}

void unit_write(const struct unit *u, uint64_t block, const void *buf, uint64_t count)
{
	bounds(u, block, count);
	if (u->fd < 0)
		die("a saved table cannot be written to");
	wrote = true;
#ifdef STORE_TEST
	static long nth;
	const char *cut = getenv("OQVR_STORE_CUT"), *flip = getenv("OQVR_STORE_FLIP");

	nth++;
	if (cut && atol(cut) == nth) {
		if (getenv("OQVR_STORE_TEAR"))
			put(u, block * BLOCK, buf, count * BLOCK / 2);
		_exit(99);
	}
	if (flip && atol(flip) == nth) {
		uint8_t *b = xmalloc(count * BLOCK);

		memcpy(b, buf, count * BLOCK);
		b[count == 1 ? 40 : count * BLOCK / 3] ^= 4;
		put(u, block * BLOCK, b, count * BLOCK);
		free(b);
		return;
	}
#endif
	put(u, block * BLOCK, buf, count * BLOCK);
}

void unit_flush(const struct unit *u)
{
#ifndef STORE_TEST	/* the tests cut the program, not the power */
	if (fsync(u->fd))
		die("unit %d cannot be flushed: %s", u->no, strerror(errno));
#endif
	posix_fadvise(u->fd, 0, 0, POSIX_FADV_DONTNEED);
}

void unit_zero(const struct unit *u, uint64_t block, uint64_t count)
{
	const uint64_t step = MIB / BLOCK;
	uint8_t *b = xmalloc(MIB);
	uint64_t i, n;

	bounds(u, block, count);
	memset(b, 0, MIB);
	for (i = 0; i < count; i += n) {
		n = count - i < step ? count - i : step;
		unit_write(u, block + i, b, n);
	}
	unit_flush(u);
	for (i = 0; i < count; i += n) {
		n = count - i < step ? count - i : step;
		unit_read(u, block + i, b, n);
		if (!all_zero(b, n * BLOCK))
			die("unit %d reads back other than written, near block %llu", u->no, U(block + i));
	}
	free(b);
}

void unit_sum(const struct unit *u, uint64_t block, uint64_t bytes, char out[65])
{
	uint8_t *b = xmalloc(MIB);
	struct sha256 s;

	sha256_init(&s);
	while (bytes) {
		uint64_t k = bytes < MIB ? bytes : MIB, n = (k + BLOCK - 1) / BLOCK;

		unit_read(u, block, b, n);
		sha256_add(&s, b, k);
		block += n;
		bytes -= k;
	}
	sha256_hex(&s, out);
	free(b);
}

size_t in_read(void *buf, size_t n)
{
	size_t done = 0;

	while (done < n) {
		ssize_t r = read(0, (uint8_t *)buf + done, n - done);

		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0)
			die("the input cannot be read: %s", strerror(errno));
		if (!r)
			break;
		done += (size_t)r;
	}
	return done;
}

void out_write(const void *buf, size_t n)
{
	const uint8_t *p = buf;

	while (n) {
		ssize_t r = write(1, p, n);

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			die("the output cannot be written: %s", strerror(errno));
		p += r;
		n -= (size_t)r;
	}
}

/* ---- numbers and sums ---- */
bool all_zero(const void *p, size_t n)
{
	const uint8_t *b = p;

	return !n || (!b[0] && !memcmp(b, b + 1, n - 1));
}

uint32_t le32(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

uint64_t le64(const uint8_t *p)
{
	return le32(p) | (uint64_t)le32(p + 4) << 32;
}

void put32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> 8 * i);
}

void put64(uint8_t *p, uint64_t v)
{
	put32(p, (uint32_t)v);
	put32(p + 4, (uint32_t)(v >> 32));
}

uint32_t crc32_of(const void *p, size_t n)
{
	const uint8_t *b = p;
	uint32_t c = 0xffffffff;

	while (n--) {
		c ^= *b++;
		for (int i = 0; i < 8; i++)
			c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
	}
	return c ^ 0xffffffff;
}
