// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-logsave: the session's logs copied from RAM to the app's read-write volume, so that the app can put them in its
 * report after a return, and after a reset that lost the RAM.
 *
 *   oqvr-logsave run     once per boot, as its own unit after the volume's mount: a new session directory under
 *                        SESSIONS, the oldest ones removed, then every PERIOD_S what the logs gained; on SIGTERM one
 *                        last copy, at most FINAL_MS long, and the end
 *   oqvr-logsave stop    ends it (SIGTERM, then SIGKILL after STOP_MS) and keeps it from starting later on this boot;
 *                        the return runs this before it closes the volume. Takes at most STOP_MS + KILL_MS
 *
 * The logs in RAM stay what they are and where every reader looks for them; this only reads them. Each goes to a file
 * of its own name (sources[]), never into another log. Unredacted: the files are root's (0700, 0600) on the volume,
 * and the app redacts what it puts in a report. No credentials or camera frames: only what sources[] names.
 *
 * SteamVR's logs (steamvr[]) are kept the same way, but never for the report: they may hold account names and
 * addresses the app's redaction does not know. They have a directory of their own, STEAMVR_SESSIONS, which the app's
 * reader never opens, and their blocks have a magic of their own, which it does not accept. The text in the blocks is
 * plain, for a person at the headset's shell (grep -a, strings).
 *
 * Bounds: SESSIONS_KEEP sessions, each at most SESSION_BLOCKS blocks with its SteamVR logs, together within
 * TOTAL_BYTES. A file keeps its first `head` blocks (the start of the session) and its last `ring` ones, which are
 * written over in turn, so it never grows past head + ring and nothing is freed while the session runs. One pass reads
 * and writes at most that much per log and its rotated older file.
 *
 * The volume full (KEEP_FREE must stay free for everybody else), read-only, gone or failing: one line says so, the
 * program ends, and the logs are in RAM only from then on. It never holds up anything: nobody waits for it but `stop`,
 * whose waits are bounded. No file stays open between passes, so the volume can be made read-only and unmounted then.
 * Its unit must not get a mount namespace of its own (no ProtectSystem= and the like): the copy of the volume's mount
 * in it would keep the filesystem open past the close.
 *
 * Every block of a file names its session, file and number and carries a CRC-32C, so that the reader in Android
 * (which reads the filesystem without replaying its journal) can tell this program's blocks from whatever else an
 * out-of-date inode may point at. Little-endian, BLOCK bytes:
 *   0 magic "OQVRLOG1" ("OQVRPRV1": SteamVR's)   8 u32 CRC-32C of the block with this field zero   12 u32 text length
 *   16 u64 number        24 session[24]   48 file[24]   72 u32 head   76 u32 ring   80 text, then zeros
 * Block n is at slot n while n < head, else at head + (n - head) % ring. The text is whole lines, running on from
 * block to block.
 *
 * Test mode: with OQVR_TEST_ROOT (a directory holding the file OQVR_TEST_ROOT) every path is under it, the volume is
 * whatever VOLROOT is on, and OQVR_TEST_PERIOD_MS and OQVR_TEST_AVAIL (free bytes) stand in.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#define VOLROOT		"/run/oqvr-vol"
#define STATE_DIR	VOLROOT "/var-lib/oqvr"
#define SESSIONS	STATE_DIR "/sessions"
#define STEAMVR_SESSIONS STATE_DIR "/steamvr-logs"
/* SteamVR's state in RAM, its user's; in it the logs of this start (logs) and of the one before (logs.previous) */
#define STEAMVR_STATE	"/run/oqvr-steamvr"
#define PIDFILE		"/tmp/oqvr/logsave.pid"
#define STOPFILE	"/tmp/oqvr/logsave.stop"
#define EXT4_MAGIC	0xef53
#define PERIOD_S	60
#define FINAL_MS	1500
#define STOP_MS		2000
#define KILL_MS		500
#define SESSIONS_KEEP	5
#define TOTAL_BYTES	(32ull << 20)
#define KEEP_FREE	(16ull << 20)
#define BLOCK		4096u
#define HDR		80u
#define TEXT		(BLOCK - HDR)
#define CHUNK		65536u
#define NAME_LEN	24

struct id {
	ino_t ino;
	off_t size;
	struct timespec mtime;
	int there;
};

/* head + ring blocks: at most 2 MiB a file, which is what the app's report takes of one */
struct source {
	const char *path, *name;
	uint32_t head, ring;
	/* what was copied: the log's inode and the bytes taken of it, and its rotated older file (PATH.1) then */
	struct id cur, old;
	off_t off;
	int skipping;		/* in a line longer than CHUNK */
	/* the block being filled */
	uint64_t n;
	uint32_t len;
	int dirty;
	int private;		/* never for the report */
	uint8_t text[TEXT];
};

static struct source sources[] = {
	{.path = "/tmp/oqvr/log/stages", .name = "stages", .head = 16, .ring = 32},
	{.path = "/tmp/kernel.log", .name = "kernel.log", .head = 128, .ring = 384},
	{.path = "/tmp/oqvr/log/monitor", .name = "monitor", .head = 64, .ring = 128},
	{.path = "/tmp/oqvr/log/client-events", .name = "client-events", .head = 16, .ring = 32},
	{.path = "/tmp/oqvr/log/client.log", .name = "client.log", .head = 128, .ring = 384},
	{.path = "/tmp/oqvr/log/bringup.log", .name = "bringup.log", .head = 16, .ring = 32},
	{.path = "/tmp/oqvr/log/menud.log", .name = "menud.log", .head = 16, .ring = 32},
	{.path = "/tmp/oqvr/log/sleepkey.log", .name = "sleepkey.log", .head = 16, .ring = 32},
};
#define N_SOURCES	(sizeof(sources) / sizeof(sources[0]))

/*
 * SteamVR's: its server, compositor and display layer, what its programs put out, the streaming client. vrserver.txt
 * can grow by megabytes in a minute: of it, as of all, the start and the latest lines.
 */
#define PRIVATE(n, h, r) {.path = n ".txt", .name = n ".txt", .head = h, .ring = r, .private = 1}
static struct source steamvr[] = {
	PRIVATE("vrserver", 16, 48),
	PRIVATE("vrcompositor", 8, 24),
	PRIVATE("display_layer", 4, 12),
	PRIVATE("serve-output", 4, 8),
	PRIVATE("vrlink-output", 4, 12),
	PRIVATE("vrclient_vrlink", 2, 4),
	PRIVATE("vrstartup", 2, 4),
	PRIVATE("hellovr-output", 1, 3),
};
#define N_STEAMVR	(sizeof(steamvr) / sizeof(steamvr[0]))
#define STEAMVR_BLOCKS	(64 + 32 + 16 + 12 + 16 + 6 + 6 + 4)
/* the files of both, the `session` file, and the two directories with room for their metadata */
#define SESSION_BLOCKS	(5 * 48 + 2 * 512 + 192 + STEAMVR_BLOCKS + 1 + 18)
_Static_assert((uint64_t)SESSION_BLOCKS * BLOCK * SESSIONS_KEEP <= TOTAL_BYTES, "the sessions' bound");

static char troot[512];
static int test_mode;
static char session[NAME_LEN];		/* NNNNNN-BOOTID8 */
static char sdir[1100], svdir[1100];	/* this session's directories under SESSIONS and STEAMVR_SESSIONS */
static dev_t vol_dev;
static char first_copy[96];
static struct timespec deadline;	/* of the last pass; 0 = none */

static const char *sys_path(char *buf, size_t len, const char *p)
{
	snprintf(buf, len, "%s%s", troot, p);
	return buf;
}

static void say(const char *fmt, ...)
{
	va_list ap;

	fputs("oqvr-logsave: ", stdout);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

/* The one line for a copy that cannot go on */
static int ram_only(const char *what, int err)
{
	if (err == ENOSPC || err == EDQUOT)
		say("logs in RAM only from here: the volume is full (%s)", what);
	else if (err == EROFS)
		say("logs in RAM only from here: the volume is read-only (%s)", what);
	else
		say("logs in RAM only from here: %s: %s", what, strerror(err));
	return -1;
}

static int read_line(const char *p, char *buf, size_t len)
{
	char path[1024];
	ssize_t n;
	int fd = open(sys_path(path, sizeof(path), p), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);

	buf[0] = 0;
	if (fd < 0)
		return -1;
	n = read(fd, buf, len - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	buf[strcspn(buf, "\r\n")] = 0;
	return buf[0] ? 0 : -1;
}

static void put32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = v >> (8 * i);
}

static uint32_t crc32c(const uint8_t *p, size_t n)
{
	static uint32_t table[256];
	uint32_t crc = ~0u;

	if (!table[1])
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;

			for (int k = 0; k < 8; k++)
				c = c & 1 ? (c >> 1) ^ 0x82F63B78u : c >> 1;
			table[i] = c;
		}
	while (n--)
		crc = table[(crc ^ *p++) & 0xff] ^ (crc >> 8);
	return ~crc;
}

/* --- time and signals --------------------------------------------------------------------------------------- */

static sigset_t term;

static struct timespec now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t;
}

static struct timespec after_ms(long ms)
{
	struct timespec t = now();

	t.tv_sec += ms / 1000;
	t.tv_nsec += ms % 1000 * 1000000;
	if (t.tv_nsec >= 1000000000) {
		t.tv_sec++;
		t.tv_nsec -= 1000000000;
	}
	return t;
}

/* Whether the last pass is over: a SIGTERM during any pass makes that one the last */
static int out_of_time(void)
{
	struct timespec t;
	sigset_t p;

	if (!deadline.tv_sec) {
		if (sigpending(&p) || !sigismember(&p, SIGTERM))
			return 0;
		deadline = after_ms(FINAL_MS);
		return 0;
	}
	t = now();
	return t.tv_sec > deadline.tv_sec || (t.tv_sec == deadline.tv_sec && t.tv_nsec >= deadline.tv_nsec);
}

/* --- the files on the volume -------------------------------------------------------------------------------- */

static int put_block(int fd, const char *magic, const char *name, uint32_t head, uint32_t ring, uint64_t n,
		     const uint8_t *text, uint32_t len)
{
	uint64_t slot = n < head ? n : head + (n - head) % ring;
	uint8_t b[BLOCK] = {0};
	ssize_t w;

	memcpy(b, magic, 8);
	put32(b + 12, len);
	put32(b + 16, n);
	put32(b + 20, n >> 32);
	memcpy(b + 24, session, strnlen(session, NAME_LEN - 1));
	memcpy(b + 48, name, strnlen(name, NAME_LEN - 1));
	put32(b + 72, head);
	put32(b + 76, ring);
	memcpy(b + HDR, text, len);
	put32(b + 8, crc32c(b, BLOCK));
	w = pwrite(fd, b, BLOCK, slot * BLOCK);
	if (w == (ssize_t)BLOCK)
		return 0;
	return ram_only(name, w < 0 ? errno : ENOSPC);
}

static int put_text(struct source *s, int fd)
{
	return put_block(fd, s->private ? "OQVRPRV1" : "OQVRLOG1", s->name, s->head, s->ring, s->n, s->text, s->len);
}

static int append(struct source *s, int fd, const char *p, size_t len)
{
	while (len) {
		size_t k = TEXT - s->len < len ? TEXT - s->len : len;

		memcpy(s->text + s->len, p, k);
		s->len += k;
		s->dirty = 1;
		p += k;
		len -= k;
		if (s->len == TEXT) {
			if (put_text(s, fd))
				return -1;
			s->n++;
			s->len = 0;
			s->dirty = 0;
		}
	}
	return 0;
}

static int note(struct source *s, int fd, const char *text)
{
	return append(s, fd, text, strlen(text));
}

/*
 * What the log @in holds from *off on, whole lines only (an unfinished last line waits for the next pass), into @out.
 * More than the file keeps anyway is left out, with a line saying so.
 */
static int copy_from(struct source *s, int in, int out, off_t *off)
{
	static char buf[CHUNK];
	off_t cap = (off_t)(s->head + s->ring) * TEXT;
	off_t end;
	struct stat st;

	if (fstat(in, &st))
		return 0;
	end = st.st_size;
	if (end - *off > cap) {
		*off = end - cap;
		s->skipping = 1;
		if (note(s, out, "[oqvr-logsave: earlier lines left out]\n"))
			return -1;
	}
	while (*off < end && !out_of_time()) {
		size_t want = end - *off < (off_t)CHUNK ? (size_t)(end - *off) : CHUNK;
		ssize_t n = pread(in, buf, want, *off);
		char *p = buf, *nl;

		if (n <= 0)
			return 0;
		nl = memrchr(buf, '\n', n);
		if (!nl) {
			if (n < (ssize_t)CHUNK && !s->skipping)
				return 0;
			if (!s->skipping && note(s, out, "[oqvr-logsave: an overlong line left out]\n"))
				return -1;
			s->skipping = 1;
			*off += n;
			continue;
		}
		if (s->skipping) {
			p = (char *)memchr(buf, '\n', n) + 1;
			s->skipping = 0;
		}
		if (append(s, out, p, nl + 1 - p))
			return -1;
		*off += nl + 1 - buf;
	}
	return 0;
}

static struct id id_of(const char *path)
{
	struct stat st;
	struct id i = {0};

	if (!lstat(path, &st) && S_ISREG(st.st_mode)) {
		i.ino = st.st_ino;
		i.size = st.st_size;
		i.mtime = st.st_mtim;
		i.there = 1;
	}
	return i;
}

static int same(const struct id *a, const struct id *b)
{
	return a->there == b->there && a->ino == b->ino && a->size == b->size &&
		a->mtime.tv_sec == b->mtime.tv_sec && a->mtime.tv_nsec == b->mtime.tv_nsec;
}

/* The end of a log's pass: its unfinished block, then to storage (the last pass leaves that to the volume's close) */
static int store(struct source *s, int out, int final, int rc)
{
	if (!rc && s->dirty) {
		rc = put_text(s, out);
		s->dirty = 0;
	}
	if (!rc && !final && fdatasync(out))
		rc = ram_only(s->name, errno);
	close(out);
	return rc;
}

/*
 * One log. Logs rotate in two ways: PATH renamed to PATH.1, or PATH copied to PATH.1 and emptied. Either way PATH.1
 * then holds what PATH held, so a changed PATH.1 (or another or a shorter PATH) means: the rest of PATH.1 from where
 * the copy was, then PATH from its start.
 */
static int copy_log(struct source *s, int dfd, int final)
{
	char path[1024], old[1040];
	struct id cur, prev;
	int in, out, rc = 0;

	sys_path(path, sizeof(path), s->path);
	snprintf(old, sizeof(old), "%s.1", path);
	cur = id_of(path);
	prev = id_of(old);
	if (!cur.there || (same(&cur, &s->cur) && same(&prev, &s->old)))
		return 0;
	out = openat(dfd, s->name, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (out < 0)
		return ram_only(s->name, errno);
	if (!same(&prev, &s->old) || (s->cur.there && cur.ino != s->cur.ino) || cur.size < s->off) {
		if (prev.there && prev.size >= s->off) {
			in = open(old, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
			if (in >= 0) {
				rc = copy_from(s, in, out, &s->off);
				close(in);
			}
		}
		s->off = 0;
		s->skipping = 0;
	}
	if (!rc) {
		in = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
		if (in >= 0) {
			rc = copy_from(s, in, out, &s->off);
			close(in);
		}
	}
	s->cur = cur;
	s->old = prev;
	return store(s, out, final, rc);
}

/*
 * A log in SteamVR's directory @dir, or -1. SteamVR's user may put anything there: only a plain file of that user's
 * own (@uid) counts, so that no link makes root copy another's file.
 */
static int open_steamvr(int dir, const char *name, uid_t uid, struct stat *st)
{
	int fd = dir < 0 ? -1 : openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);

	if (fd >= 0 && !fstat(fd, st) && S_ISREG(st->st_mode) && st->st_uid == uid)
		return fd;
	if (fd >= 0)
		close(fd);
	return -1;
}

/*
 * One log of SteamVR's. A long NAME.txt is moved to NAME.previous.txt, and each start of SteamVR moves the directory
 * @logs to @previous: the rest of the file the copy was in comes from wherever that file (its inode) is now, then
 * NAME.txt from its start.
 */
static int copy_steamvr(struct source *s, int logs, int previous, uid_t uid, int dfd, int final)
{
	char moved[64];
	const struct {
		int dir;
		const char *name;
	} was[] = {{logs, moved}, {previous, s->name}, {previous, moved}};
	int in, old, out, found = 0, rc = 0;
	struct stat st, o;
	struct id cur;

	in = open_steamvr(logs, s->name, uid, &st);
	if (in < 0)
		return 0;
	cur = (struct id){.ino = st.st_ino, .size = st.st_size, .mtime = st.st_mtim, .there = 1};
	if (same(&cur, &s->cur)) {
		close(in);
		return 0;
	}
	out = openat(dfd, s->name, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (out < 0) {
		rc = errno;
		close(in);
		return ram_only(s->name, rc);
	}
	if (s->cur.there && (cur.ino != s->cur.ino || cur.size < s->off)) {
		snprintf(moved, sizeof(moved), "%.*s.previous.txt", (int)strlen(s->name) - 4, s->name);
		for (size_t i = 0; !found && i < sizeof(was) / sizeof(was[0]); i++) {
			old = open_steamvr(was[i].dir, was[i].name, uid, &o);
			if (old < 0)
				continue;
			found = o.st_ino == s->cur.ino && o.st_size >= s->off;
			if (found)
				rc = copy_from(s, old, out, &s->off);
			close(old);
		}
		s->off = 0;
		s->skipping = 0;
	}
	if (!rc)
		rc = copy_from(s, in, out, &s->off);
	close(in);
	s->cur = cur;
	return store(s, out, final, rc);
}

/* SteamVR's logs, if it ran on this boot */
static int pass_steamvr(int final)
{
	const int how = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
	int state, logs, previous, dfd, rc = 0;
	struct stat st;
	char p[1024];

	state = open(sys_path(p, sizeof(p), STEAMVR_STATE), how);
	if (state < 0)
		return 0;
	logs = openat(state, "logs", how);
	previous = openat(state, "logs.previous", how);
	if (logs >= 0 && !fstat(state, &st)) {
		dfd = open(svdir, how);
		if (dfd < 0)
			rc = ram_only(STEAMVR_SESSIONS, errno);
		for (size_t i = 0; !rc && i < N_STEAMVR && !out_of_time(); i++)
			rc = copy_steamvr(&steamvr[i], logs, previous, st.st_uid, dfd, final);
		if (dfd >= 0)
			close(dfd);
	}
	if (previous >= 0)
		close(previous);
	if (logs >= 0)
		close(logs);
	close(state);
	return rc;
}

/* The `session` file: one block, written anew each pass, so its last_copy says how far the copies go */
static int put_session(int dfd, int final)
{
	char text[TEXT], boot[64], tag[64], up[64], why[256];
	struct utsname u;
	int fd, n, rc;

	read_line("/proc/sys/kernel/random/boot_id", boot, sizeof(boot));
	read_line("/tmp/oqvr/launch-id", tag, sizeof(tag));
	read_line("/tmp/oqvr/boot-warm", why, sizeof(why));
	read_line("/proc/uptime", up, sizeof(up));
	up[strcspn(up, " ")] = 0;
	if (uname(&u))
		memset(&u, 0, sizeof(u));
	if (!first_copy[0])
		snprintf(first_copy, sizeof(first_copy), "uptime %s s, clock %lld", up, (long long)time(NULL));
	n = snprintf(text, sizeof(text), "session %s\nboot_id %s\nlaunch %s\nkernel %s\nfirst_copy %s\n"
		     "last_copy uptime %s s, clock %lld%s\n%s%s%s", session, boot, tag[0] ? tag : "none", u.release,
		     first_copy, up, (long long)time(NULL), final ? " (the end)" : "", why[0] ? "return " : "", why,
		     why[0] ? "\n" : "");
	fd = openat(dfd, "session", O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
		return ram_only("session", errno);
	rc = put_block(fd, "OQVRLOG1", "session", 1, 1, 0, (uint8_t *)text, n);
	if (!rc && !final && fdatasync(fd))
		rc = ram_only("session", errno);
	close(fd);
	return rc;
}

/* @fd (shown as @what) is on the volume's filesystem: a link an earlier program left could lead elsewhere */
static int on_volume(int fd, const char *what)
{
	struct stat st;

	if (fstat(fd, &st))
		return ram_only(what, errno);
	return st.st_dev == vol_dev ? 0 : ram_only(what, EXDEV);
}

/* The volume still there, writable and with KEEP_FREE to spare for others (root could use the reserve too) */
static int usable(int dfd)
{
	const char *t = test_mode ? getenv("OQVR_TEST_AVAIL") : NULL;
	struct statvfs v;
	uint64_t avail;

	if (on_volume(dfd, SESSIONS))
		return -1;
	if (fstatvfs(dfd, &v))
		return ram_only(SESSIONS, errno);
	if (v.f_flag & ST_RDONLY)
		return ram_only(SESSIONS, EROFS);
	avail = t ? strtoull(t, NULL, 10) : (uint64_t)v.f_bavail * v.f_frsize;
	return avail < KEEP_FREE ? ram_only(SESSIONS, ENOSPC) : 0;
}

static int pass(int final)
{
	int dfd = open(sdir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC), rc;

	if (dfd < 0)
		return ram_only(SESSIONS, errno);
	rc = usable(dfd);
	if (!rc)
		rc = put_session(dfd, final);
	for (size_t i = 0; !rc && i < N_SOURCES && !out_of_time(); i++)
		rc = copy_log(&sources[i], dfd, final);
	close(dfd);
	return rc ? rc : pass_steamvr(final);
}

/* --- the sessions --------------------------------------------------------------------------------------------- */

static int is_session(const char *n)
{
	size_t i;

	for (i = 0; i < 15; i++)
		if (i == 6 ? n[i] != '-' : !(n[i] >= '0' && n[i] <= '9') && !(i > 6 && n[i] >= 'a' && n[i] <= 'f'))
			return 0;
	return !n[15];
}

static int by_name(const void *a, const void *b)
{
	return strcmp(a, b);
}

/* A session's directory with its plain files; anything else in it stays, and the directory with it */
static void remove_session(int top, const char *name)
{
	struct dirent *e;
	int fd = openat(top, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	DIR *d = fd < 0 ? NULL : fdopendir(fd);

	if (!d) {
		if (fd >= 0)
			close(fd);
		return;
	}
	while ((e = readdir(d)))
		if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
			unlinkat(dirfd(d), e->d_name, 0);
	closedir(d);
	if (unlinkat(top, name, AT_REMOVEDIR))
		say("session %s not removed: %s", name, strerror(errno));
}

/* This boot's directory under @base into @dir (the first call names it), the oldest removed: SESSIONS_KEEP stay */
static int session_dir(const char *base, char *dir, size_t len)
{
	static char names[512][16];
	char p[1024], boot[64];
	struct dirent *e;
	size_t n = 0, i;
	int top, err;
	DIR *d;

	if (mkdir(sys_path(p, sizeof(p), base), 0700) && errno != EEXIST)
		return ram_only(p, errno);
	top = open(p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (top < 0)
		return ram_only(p, errno);
	d = fdopendir(top);
	if (!d) {
		err = errno;
		close(top);
		return ram_only(p, err);
	}
	/* Before anything is removed in it */
	if (on_volume(top, base)) {
		closedir(d);
		return -1;
	}
	while (n < 512 && (e = readdir(d)))
		if (is_session(e->d_name))
			memcpy(names[n++], e->d_name, 16);
	qsort(names, n, sizeof(names[0]), by_name);
	if (!session[0]) {
		/* a number above every other's */
		read_line("/proc/sys/kernel/random/boot_id", boot, sizeof(boot));
		snprintf(session, sizeof(session), "%06ld-%.8s",
			 n ? (strtol(names[n - 1], NULL, 10) + 1) % 1000000 : 1, boot);
	}
	for (i = 0; i + SESSIONS_KEEP - 1 < n; i++)
		remove_session(top, names[i]);
	if (usable(top)) {
		closedir(d);
		return -1;
	}
	err = mkdirat(top, session, 0700) ? errno : 0;
	closedir(d);
	if (err)
		return ram_only(session, err);
	snprintf(dir, len, "%s/%s", p, session);
	return 0;
}

/* This boot's session: a directory for the logs the app reads and one for SteamVR's, both root's alone */
static int new_session(void)
{
	char p[1024], boot[64];

	if (read_line("/proc/sys/kernel/random/boot_id", boot, sizeof(boot)) || strspn(boot, "0123456789abcdef") != 8)
		return ram_only("boot_id", EINVAL);
	/* STATE_DIR is not only this program's: open to read whatever the umask */
	sys_path(p, sizeof(p), STATE_DIR);
	if (!mkdir(p, 0755) ? chmod(p, 0755) : errno != EEXIST)
		return ram_only(p, errno);
	return session_dir(SESSIONS, sdir, sizeof(sdir)) || session_dir(STEAMVR_SESSIONS, svdir, sizeof(svdir)) ? -1 : 0;
}

/* --- run and stop --------------------------------------------------------------------------------------------- */

/* Start time of @pid (clock ticks), 0 if there is none: tells it from a later process with its number */
static unsigned long long started(long pid)
{
	char p[64], b[1024], *c;
	unsigned long long t = 0;
	ssize_t n;
	int fd;

	snprintf(p, sizeof(p), "/proc/%ld/stat", pid);
	fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	n = read(fd, b, sizeof(b) - 1);
	close(fd);
	b[n > 0 ? n : 0] = 0;
	c = strrchr(b, ')');
	/* a zombie holds nothing any more */
	if (!c || c[1] != ' ' || c[2] == 'Z' ||
	    sscanf(c + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %*u %*u %*d %*d %*d %*d %*d %*d %llu", &t) != 1)
		return 0;
	return t;
}

static int do_run(void)
{
	const char *t = test_mode ? getenv("OQVR_TEST_PERIOD_MS") : NULL;
	long ms = t ? atol(t) : PERIOD_S * 1000L;
	struct timespec period = {ms / 1000, ms % 1000 * 1000000};
	char p[1024], q[1024];
	struct stat st, up;
	struct statfs fs;
	int fd;

	umask(077);
	sigemptyset(&term);
	sigaddset(&term, SIGTERM);
	sigprocmask(SIG_BLOCK, &term, NULL);
	/* The mark first, then the look at STOPFILE: `stop` does it the other way round, so one of them sees the other */
	fd = open(sys_path(p, sizeof(p), PIDFILE), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		say("not started: %s", errno == EEXIST ? "it ran on this boot already" : strerror(errno));
		return 1;
	}
	dprintf(fd, "%ld %llu\n", (long)getpid(), started(getpid()));
	close(fd);
	if (!access(sys_path(q, sizeof(q), STOPFILE), F_OK))
		return 0;
	if (!test_mode) {
		if (stat(VOLROOT, &st) || stat("/run", &up) || statfs(VOLROOT, &fs) || st.st_dev == up.st_dev ||
		    fs.f_type != EXT4_MAGIC) {
			say("logs in RAM only: no volume is mounted on %s", VOLROOT);
			return 0;
		}
	} else if (stat(sys_path(q, sizeof(q), VOLROOT), &st)) {
		say("logs in RAM only: %s: %s", VOLROOT, strerror(errno));
		return 0;
	}
	vol_dev = st.st_dev;
	if (new_session())
		return 0;
	say("this session's logs go to the volume every %d s: %s", PERIOD_S, session);
	while (!pass(0)) {
		if (sigtimedwait(&term, NULL, &period) != SIGTERM)
			continue;
		/* The end: the return, or systemd stopping the unit */
		if (!deadline.tv_sec)
			deadline = after_ms(FINAL_MS);
		if (!pass(1))
			say("last copy made: %s", session);
		break;
	}
	return 0;
}

static int gone(long pid, unsigned long long t, long ms)
{
	const struct timespec step = {0, 20000000};

	for (; ms > 0; ms -= 20) {
		if (started(pid) != t)
			return 1;
		nanosleep(&step, NULL);
	}
	return started(pid) != t;
}

static int do_stop(void)
{
	char p[1024], b[64];
	unsigned long long t;
	long pid;
	int fd;

	fd = open(sys_path(p, sizeof(p), STOPFILE), O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd >= 0)
		close(fd);
	if (read_line(PIDFILE, b, sizeof(b)) || sscanf(b, "%ld %llu", &pid, &t) != 2 || pid <= 1 || !t ||
	    started(pid) != t) {
		say("not running");
		return 0;
	}
	kill(pid, SIGTERM);
	if (gone(pid, t, STOP_MS)) {
		say("ended");
		return 0;
	}
	kill(pid, SIGKILL);
	if (gone(pid, t, KILL_MS)) {
		say("killed after %d ms: its last copy may be short", STOP_MS);
		return 0;
	}
	say("still there after a SIGKILL (held in the kernel)");
	return 1;
}

int main(int argc, char **argv)
{
	const char *root = getenv("OQVR_TEST_ROOT");
	char p[600];
	struct stat st;

	if (root && *root) {
		snprintf(p, sizeof(p), "%s/OQVR_TEST_ROOT", root);
		if (root[0] != '/' || strlen(root) > 400 || stat(p, &st) || !S_ISREG(st.st_mode)) {
			fprintf(stderr, "oqvr-logsave: bad OQVR_TEST_ROOT\n");
			return 2;
		}
		snprintf(troot, sizeof(troot), "%s", root);
		test_mode = 1;
	}
	if (argc == 2 && !strcmp(argv[1], "run"))
		return do_run();
	if (argc == 2 && !strcmp(argv[1], "stop"))
		return do_stop();
	fprintf(stderr, "usage: oqvr-logsave run | stop\n");
	return 2;
}
