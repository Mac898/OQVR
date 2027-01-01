// SPDX-License-Identifier: GPL-3.0-or-later
#include "starter.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

bool say_kmsg;

const char *P(const char *fmt, ...)
{
	static char ring[8][512];
	static int at;
	char *s = ring[at++ % 8];
	size_t k = 0;
	va_list a;

#ifdef STARTER_TEST
	const char *root = getenv("STARTER_ROOT");

	if (root)
		k = snprintf(s, 256, "%s", root);
#endif
	va_start(a, fmt);
	vsnprintf(s + k, 512 - k, fmt, a);
	va_end(a);
	return s;
}

void say(const char *fmt, ...)
{
	char s[600];
	int n, fd;
	va_list a;

	n = snprintf(s, sizeof s, say_kmsg ? "<5>starter: " : "starter: ");
	va_start(a, fmt);
	vsnprintf(s + n, sizeof s - n - 1, fmt, a);
	va_end(a);
	n = strlen(s);
	s[n++] = '\n';
	fd = say_kmsg ? open(P("/dev/kmsg"), O_WRONLY | O_CLOEXEC) : -1;
	if (write(fd < 0 ? 2 : fd, s, n) < 0) { }
	if (fd >= 0)
		close(fd);
}

bool read_all(const char *path, size_t max, struct buf *out)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	size_t cap = 4096;
	ssize_t r = -1;

	*out = (struct buf){ 0 };
	if (fd < 0)
		return false;
	out->p = malloc(cap + 1);
	while (out->p && (r = read(fd, out->p + out->n, cap - out->n)) > 0) {
		out->n += r;
		if (out->n > max)
			break;
		if (out->n == cap)
			out->p = realloc(out->p, (cap *= 2) + 1);
	}
	close(fd);
	if (r || !out->p) {
		free(out->p);
		*out = (struct buf){ 0 };
		return false;
	}
	out->p[out->n] = 0;
	return true;
}

char *read_line(const char *path, char *out, size_t n)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	ssize_t r = fd < 0 ? 0 : read(fd, out, n - 1);

	if (fd >= 0)
		close(fd);
	out[r > 0 ? r : 0] = 0;
	out[strcspn(out, "\n")] = 0;
	return out;
}

bool read_num(const char *path, long *out)
{
	char s[32], *end;

	read_line(path, s, sizeof s);
	errno = 0;
	*out = strtol(s, &end, 10);
	return *s && !*end && !errno;
}

bool put(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	bool ok = fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text);

	if (!ok)
		say("%s: %s", path, strerror(errno));
	if (fd >= 0)
		close(fd);
	return ok;
}

bool save(const char *path, const void *p, size_t n)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	const char *c = p;
	ssize_t r = 0;

	while (fd >= 0 && n && (r = write(fd, c, n)) > 0)
		c += r, n -= r;
	if (fd >= 0)
		close(fd);
	if (fd < 0 || n) {
		say("%s: %s", path, strerror(errno));
		return false;
	}
	return true;
}

bool cmdline_word(const char *key, char *out, size_t n)
{
	struct buf b;
	size_t k = strlen(key);
	bool found = false;

	*out = 0;
	if (!read_all(P("/proc/cmdline"), 16384, &b))
		return false;
	for (char *w = strtok((char *)b.p, " \n"); w; w = strtok(NULL, " \n"))
		if (!strncmp(w, key, k) && w[k] == '=') {
			snprintf(out, n, "%s", w + k + 1);
			found = true;
		}
	free(b.p);
	return found;
}

long uptime_s(void)
{
	struct timespec t;

	clock_gettime(CLOCK_BOOTTIME, &t);
	return t.tv_sec;
}

int run_wait(char *const argv[], int seconds)
{
	long end = uptime_s() + seconds;
	pid_t pid = fork();
	int st;

	if (!pid) {
		execv(argv[0], argv);
		_exit(127);
	}
	while (pid > 0) {
		pid_t r = waitpid(pid, &st, WNOHANG);

		if (r == pid)
			return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
		if (r < 0 || uptime_s() > end) {
			kill(pid, SIGKILL);
			break;
		}
		usleep(20000);
	}
	return -1;
}

// The partition with the GPT name NAME, by a node of our own (this kernel makes none), opened read only.
int open_partition(const char *name, uint64_t *size)
{
	DIR *d = opendir(P("/sys/class/block"));
	struct dirent *e;
	unsigned int maj = 0, min = 0;
	int found = 0, fd;
	long sectors = 0;
	char node[96];

	while (d && (e = readdir(d))) {
		unsigned int a, b;
		char want[80], line[32];
		struct buf u;

		snprintf(want, sizeof want, "\nPARTNAME=%s\n", name);
		if (e->d_name[0] == '.' || !read_all(P("/sys/class/block/%s/uevent", e->d_name), 4096, &u))
			continue;
		if (strstr((char *)u.p, want) && read_num(P("/sys/class/block/%s/size", e->d_name), &sectors) &&
		    sscanf(read_line(P("/sys/class/block/%s/dev", e->d_name), line, sizeof line), "%u:%u", &a, &b) == 2)
			maj = a, min = b, found++;
		free(u.p);
	}
	if (d)
		closedir(d);
	if (found != 1) {               // none, or a name that is there twice
		errno = found ? EEXIST : ENOENT;
		return -1;
	}
	snprintf(node, sizeof node, "%s/part-%u-%u", P(RUN), maj, min);
	if (mknod(node, S_IFBLK | 0400, makedev(maj, min)) && errno != EEXIST)
		return -1;
	fd = open(node, O_RDONLY | O_CLOEXEC);
	unlink(node);
	*size = (uint64_t)sectors * 512;
	return fd;
}

// SHA-256 (FIPS 180-4)
static uint32_t ror(uint32_t x, int n) { return x >> n | x << (32 - n); }

static void sha_block(uint32_t h[8], const uint8_t *p)
{
	static const uint32_t K[64] = {
		0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
		0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
		0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
		0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
		0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
		0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
		0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
		0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
	uint32_t w[64], s[8];

	for (int i = 0; i < 16; i++)
		w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
	for (int i = 16; i < 64; i++)
		w[i] = w[i - 16] + w[i - 7] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) +
		       (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
	memcpy(s, h, 32);
	for (int i = 0; i < 64; i++) {
		uint32_t a = s[7] + (ror(s[4], 6) ^ ror(s[4], 11) ^ ror(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) +
			     K[i] + w[i];
		uint32_t b = (ror(s[0], 2) ^ ror(s[0], 13) ^ ror(s[0], 22)) +
			     ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));

		memmove(s + 1, s, 28);
		s[4] += a;
		s[0] = a + b;
	}
	for (int i = 0; i < 8; i++)
		h[i] += s[i];
}

void sha256_hex(const void *data, size_t n, char out[65])
{
	uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
	const uint8_t *p = data;
	uint8_t last[128] = { 0 };
	size_t i, rest = n % 64, pad = rest < 56 ? 64 : 128;

	for (i = 0; i + 64 <= n; i += 64)
		sha_block(h, p + i);
	memcpy(last, p + i, rest);
	last[rest] = 0x80;
	for (int k = 0; k < 8; k++)
		last[pad - 1 - k] = (uint64_t)n * 8 >> (8 * k);
	sha_block(h, last);
	if (pad == 128)
		sha_block(h, last + 64);
	for (int k = 0; k < 8; k++)
		sprintf(out + 8 * k, "%08x", h[k]);
}
