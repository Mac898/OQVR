// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-usbd: the headset's end of the USB interface that the web installer and tools/oqvr-usb.py talk to. README.md
 * has the protocol and the helper's contract.
 *
 *   oqvr-usbd --role installer|system --helper PROGRAM (--ffs DIR | --socket PATH)
 *             [--about WORDS] [--locked FILE] [--battery FILE] [--files DIR] [--idle SECONDS]
 *
 *   --role     installer: a system in RAM that may read partitions. system: the installed Linux, which may not
 *   --helper   does everything that touches storage. This program opens no partition and no disk
 *   --ffs      a mounted FunctionFS (oqvr-usb-gadget makes it)
 *   --socket   the same protocol on a Unix socket, for tests
 *   --about    words for the greeting, such as "model=hollywood version=0.7.0"
 *   --locked   while FILE exists every request is refused: the headset waits for its PIN. A system then ends
 *   --battery  the charge in percent. Without it, or below 50, nothing is written: a headset that goes off while its
 *              partition table is written does not start Android again without a PC
 *   --files    tests only: the helper works on the image files in DIR. Without it every request that writes is refused
 *   --idle     tests only: a system ends after so long without a request, in place of an hour
 *
 * One thread does the requests with blocking transfers. In FunctionFS mode the main thread takes the cable's events and
 * the host's reset, and interrupts the other one with a signal. In the role system a third one watches for the end: this
 * program running is the user's consent there, so it must not outlast what the user had in mind.
 */
#define _GNU_SOURCE
#include "../../installer/headset/sha256.h"
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usb/functionfs.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define VERSION		"1"
#define MAGIC		0x3155514fu	/* "OQU1" */
#define REQUEST_MAX	255
#define TEXT_MAX	(64u << 10)
#define DATA_MAX	(128u << 10)
#define PIECE		(4u << 20)	/* what a read gives a sum for; whole data frames */
#define LIST_MAX	(1u << 20)	/* a backup's list */
#define IMAGE_MAX	(1ull << 30)	/* a system partition */
#define WAIT_S		2		/* a sign of life for the host, which gives up after 15 s of silence */
#define RESET_S		3
#define KEY_FILE	"/run/oqvr-state/recovery-key"	/* there while the first start shows it; oqvr-usb-helper reads it */
#define BATTERY_MIN	50
#define IDLE_S		3600		/* a forgotten switch would serve the next PC the headset charges at */
#define UNPLUGGED_S	10		/* shorter is a PC that sets the link up anew, or a plug that was turned */
#define PLACE_MAX	56
#define COPIED_MAX	512

enum { REQUEST = 1, OK, ERR, INFO, DATA };
struct frame {
	uint32_t magic, type, length, zero;	/* little-endian */
};

static const char *helper, *about = "", *locked, *battery, *files, *cable;
static bool installer;
static int in_fd = -1, out_fd = -1;	/* from the host, to the host */
static bool on_socket;

/* A session ends when want, set by the main thread, is no longer the number it began with. */
static atomic_uint want;
static unsigned int current;
static bool broken;	/* or when a transfer fails, or the two ends no longer agree on what comes next */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static bool plugged;
static pthread_t server;

/* For the end of a system: when the last request came or ended, and when the cable went, 0 while it is in or never was */
static _Atomic double last, unplugged;
static atomic_bool busy, over;

/* The session's state; hello clears it */
static char token[17];

/* What the PC has read to its end since this program started. make-room wants all of it: there is no backup otherwise */
static char copied[COPIED_MAX][PLACE_MAX];
static size_t n_copied;

static char text[TEXT_MAX + 1];		/* a helper's output */
static uint8_t data[DATA_MAX], listed[LIST_MAX];

static void say(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	fputs("oqvr-usbd: ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
}

static void die(const char *what)
{
	say("%s: %s", what, strerror(errno));
	exit(1);
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_BOOTTIME, &t);	/* goes on while the headset sleeps */
	return t.tv_sec + t.tv_nsec / 1e9;
}

/* ---- the link ---------------------------------------------------------------------------------------------------- */
static bool stopped(void)
{
	if (broken)
		return true;
	if (on_socket) {
		struct pollfd p = { .fd = in_fd, .events = POLLRDHUP };

		return poll(&p, 1, 0) > 0;
	}
	return atomic_load(&want) != current;
}

/* All n bytes, or false: the cable is out, or the host has reset the link. */
static bool get(void *buf, size_t n)
{
	for (char *p = buf; n && !broken;) {
		ssize_t r = atomic_load(&want) == current ? read(in_fd, p, n) : 0;

		if (r > 0) {
			p += r;
			n -= r;
		} else if (!r || errno != EINTR) {
			broken = true;
		}
	}
	return !broken;
}

static bool put(const void *buf, size_t n)
{
	for (const char *p = buf; n && !broken;) {
		ssize_t r = atomic_load(&want) == current ? write(out_fd, p, n) : 0;

		if (r > 0) {
			p += r;
			n -= r;
		} else if (!r || errno != EINTR) {
			broken = true;
		}
	}
	return !broken;
}

static bool send_frame(uint32_t type, const void *buf, size_t n)
{
	struct frame f = { htole32(MAGIC), htole32(type), htole32(n), 0 };

	return put(&f, sizeof(f)) && put(buf, n);
}

static bool answer(uint32_t type, const char *fmt, ...)
{
	char line[512];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (n >= (int)sizeof(line))
		n = sizeof(line) - 1;
	if (type == ERR)
		say("refused: %s", line);
	return send_frame(type, line, n);
}

/* ---- the helper -------------------------------------------------------------------------------------------------- */
struct child {
	pid_t pid;
	int in, out;	/* its stdin and stdout, not blocking */
	size_t n;	/* of its output in text */
	bool cut;	/* it said more than text holds; the end of it is there */
	bool writes;	/* never killed: it may be in the middle of a write */
};

static void shut(int *fd)
{
	if (*fd >= 0)
		close(*fd);
	*fd = -1;
}

static bool spawn(struct child *c, bool writes, bool feed, const char *a, const char *b, const char *d, const char *e)
{
	const char *argv[] = { helper, a, b, d, e, NULL };
	posix_spawn_file_actions_t act;
	posix_spawnattr_t attr;
	sigset_t def;
	int i[2] = { -1, -1 }, o[2], rc;

	*c = (struct child){ .pid = -1, .in = -1, .out = -1, .writes = writes };
	if (pipe2(o, O_CLOEXEC))
		return false;
	if (feed && pipe2(i, O_CLOEXEC)) {
		close(o[0]);
		close(o[1]);
		return false;
	}
	posix_spawn_file_actions_init(&act);
	if (feed)
		posix_spawn_file_actions_adddup2(&act, i[0], 0);
	else
		posix_spawn_file_actions_addopen(&act, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_adddup2(&act, o[1], 1);
	posix_spawnattr_init(&attr);
	sigemptyset(&def);
	sigaddset(&def, SIGPIPE);
	posix_spawnattr_setsigdefault(&attr, &def);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF);
	rc = posix_spawn(&c->pid, helper, &act, &attr, (char **)argv, environ);
	posix_spawnattr_destroy(&attr);
	posix_spawn_file_actions_destroy(&act);
	close(o[1]);
	if (feed)
		close(i[0]);
	c->out = o[0];
	c->in = i[1];
	if (rc) {
		say("%s: %s", helper, strerror(rc));
		shut(&c->in);
		shut(&c->out);
		return false;
	}
	fcntl(c->out, F_SETFL, O_NONBLOCK);
	if (feed)
		fcntl(c->in, F_SETFL, O_NONBLOCK);
	return true;
}

/* Takes what the helper has said into text; false at its end. */
static bool collect(struct child *c)
{
	char more[4096];
	ssize_t r = read(c->out, more, sizeof(more));

	if (r > 0) {
		if (c->n + r > TEXT_MAX) {
			c->cut = true;
			c->n = 0;
		}
		memcpy(text + c->n, more, r);
		c->n += r;
	}
	return r > 0 || (r < 0 && (errno == EAGAIN || errno == EINTR));
}

/* Gives the helper n bytes. False if it no longer takes any, or the host is gone. */
static bool feed(struct child *c, const uint8_t *p, size_t n)
{
	double said = now();

	while (n) {
		struct pollfd fds[] = { { c->in, POLLOUT, 0 }, { c->out, POLLIN, 0 } };
		ssize_t r;

		if (stopped())
			return false;
		if (now() - said > WAIT_S) {
			answer(INFO, "wait");
			said = now();
		}
		if (poll(fds, 2, 1000) <= 0)
			continue;
		if (fds[1].revents)
			collect(c);
		if (!fds[0].revents)
			continue;
		r = write(c->in, p, n);
		if (r > 0) {
			p += r;
			n -= r;
		} else if (errno != EAGAIN && errno != EINTR) {
			return false;
		}
	}
	return true;
}

/*
 * Waits for the helper's end; true if it did what it was asked. One that writes is waited for whatever the host does,
 * another is stopped with the session.
 */
static bool finish(struct child *c)
{
	double said = now();
	bool open = true;
	int status;

	shut(&c->in);
	for (;;) {
		struct pollfd p = { c->out, POLLIN, 0 };
		pid_t r;

		if (!c->writes && stopped())
			kill(c->pid, SIGKILL);
		if (open && poll(&p, 1, 200) > 0)
			open = collect(c);
		if (!open)
			usleep(20000);
		r = waitpid(c->pid, &status, WNOHANG);
		if (r == c->pid) {
			while (open && poll(&p, 1, 0) > 0)
				open = collect(c);
			break;
		}
		if (now() - said > WAIT_S && !stopped()) {
			answer(INFO, "wait");
			said = now();
		}
	}
	shut(&c->out);
	while (c->n && text[c->n - 1] == '\n')
		c->n--;
	text[c->n] = 0;
	return WIFEXITED(status) && !WEXITSTATUS(status) && !c->cut;
}

/* The helper's own last line is the reason. */
static bool failed(const char *what)
{
	char *line = strrchr(text, '\n');

	line = line ? line + 1 : text;
	for (char *p = line; *p; p++)
		if (*p < ' ' || *p > '~')
			*p = '?';
	return answer(ERR, "helper %.300s", *line ? line : what);
}

/* A helper without input whose output is the answer, in text. */
static bool run(bool writes, const char *a, const char *b, const char *what)
{
	struct child c;

	text[0] = 0;
	if (spawn(&c, writes, false, a, b, NULL, NULL) && finish(&c))
		return true;
	failed(what);
	return false;
}

static void random_hex(char hex[17])
{
	uint64_t r;

	if (getrandom(&r, sizeof(r), 0) != sizeof(r))
		die("getrandom");
	sprintf(hex, "%016llx", (unsigned long long)r);
}

static bool is_locked(void)
{
	return locked && !access(locked, F_OK);
}

static void refuse_locked(void)
{
	token[0] = 0;
	answer(ERR, "locked The headset is locked. Enter the PIN in the headset.");
}

/* ---- requests ---------------------------------------------------------------------------------------------------- */
static bool number(const char *s, uint64_t *v)
{
	size_t n = strspn(s, "0123456789");

	if (!n || n > 15 || s[n] || (*s == '0' && n > 1))
		return false;
	*v = strtoull(s, NULL, 10);
	return true;
}

static bool hex(const char *s, size_t n)
{
	return strlen(s) == n && strspn(s, "0123456789abcdef") == n;
}

/* UNIT/REGION, as the helper's list has it */
static bool place(const char *s)
{
	size_t n = *s >= '0' && *s <= '9' && s[1] == '/' ? strspn(s + 2, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") : 0;

	return n && n + 3 <= PLACE_MAX && !s[2 + n];
}

static bool was_copied(const char *id)
{
	for (size_t i = 0; i < n_copied; i++)
		if (!strcmp(copied[i], id))
			return true;
	return false;
}

/* Every region of the helper's list; false with the request answered. */
static bool backup_made(void)
{
	size_t regions = 0;

	if (!run(false, "list", NULL, "The partitions could not be listed."))
		return false;
	for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
		char unit, name[PLACE_MAX - 2], id[PLACE_MAX];

		if (sscanf(line, "region %c %53s", &unit, name) != 2)
			continue;
		snprintf(id, sizeof(id), "%c/%s", unit, name);
		if (!was_copied(id)) {
			answer(ERR, "backup The backup is not complete: %s is missing.", id);
			return false;
		}
		regions++;
	}
	if (!regions)
		answer(ERR, "backup There is no backup.");
	return regions;
}

static bool battery_enough(void)
{
	FILE *f = battery ? fopen(battery, "re") : NULL;
	int percent = -1;

	if (f && fscanf(f, "%d", &percent) != 1)
		percent = -1;
	if (f)
		fclose(f);
	if (percent < 0)
		answer(ERR, "battery The headset's battery cannot be read, so nothing is written.");
	else if (percent < BATTERY_MIN)
		answer(ERR, "battery Charge the headset to %d %% first. It has %d %%.", BATTERY_MIN, percent);
	return percent >= BATTERY_MIN;
}

/*
 * The whole region is read and hashed each time, but only FROM to TO is sent. The sum of every piece goes along, also of
 * those that are not sent: so the PC finds what it has to ask for again, be it damaged on the way or changed on the storage.
 */
static void do_read(const char *id, const char *from_word, const char *to_word)
{
	uint64_t from, to, at = 0;
	double said = now();
	struct child c;
	struct sha256 s, piece;
	char sum[65];
	bool ok = true;

	if (!place(id) || !number(from_word, &from) || !number(to_word, &to) || from > to) {
		answer(ERR, "protocol read needs a partition and two offsets.");
		return;
	}
	if (!spawn(&c, false, false, "read", id, NULL, NULL)) {
		answer(ERR, "helper %s could not be read.", id);
		return;
	}
	fcntl(c.out, F_SETFL, 0);
	fcntl(c.out, F_SETPIPE_SZ, 1 << 20);
	sha256_init(&s);
	while (ok) {
		size_t n = 0, lo, hi;

		while (n < DATA_MAX && !stopped()) {
			struct pollfd p = { c.out, POLLIN, 0 };

			if (poll(&p, 1, 1000) > 0) {
				ssize_t r = read(c.out, data + n, DATA_MAX - n);

				if (r <= 0)
					break;
				n += r;
			}
			if (now() - said > WAIT_S) {
				answer(INFO, "wait");
				said = now();
			}
		}
		if (!n || stopped())
			break;
		lo = from <= at ? 0 : from - at < n ? from - at : n;
		hi = to <= at ? 0 : to - at < n ? to - at : n;
		sha256_add(&s, data, n);
		if (!(at % PIECE))
			sha256_init(&piece);
		sha256_add(&piece, data, n);
		at += n;
		if (lo < hi) {
			ok = send_frame(DATA, data + lo, hi - lo);
			said = now();
		}
		if (ok && !(at % PIECE)) {
			sha256_hex(&piece, sum);
			ok = answer(INFO, "sum %llu %s", (unsigned long long)(at / PIECE - 1), sum);
			said = now();
		}
	}
	ok = finish(&c);
	if (stopped())
		return;
	if (!ok || at < to) {
		answer(ERR, "helper %s could not be read (%llu bytes came).", id, (unsigned long long)at);
		return;
	}
	if (at % PIECE) {
		sha256_hex(&piece, sum);
		answer(INFO, "sum %llu %s", (unsigned long long)(at / PIECE), sum);
	}
	sha256_hex(&s, sum);
	if (!was_copied(id) && n_copied < COPIED_MAX)
		strcpy(copied[n_copied++], id);
	answer(OK, "%llu %s", (unsigned long long)at, sum);
}

/* Asks the host for n bytes. */
static bool fetch(uint8_t *to, size_t n)
{
	while (n) {
		size_t part = n < DATA_MAX ? n : DATA_MAX;
		struct frame f;

		if (!answer(INFO, "send %zu", part) || !get(&f, sizeof(f)))
			return false;
		if (le32toh(f.magic) != MAGIC || le32toh(f.type) != DATA || le32toh(f.length) != part || f.zero) {
			answer(ERR, "protocol The PC sent something else than %zu bytes.", part);
			broken = true;
			return false;
		}
		if (!get(to, part))
			return false;
		to += part;
		n -= part;
	}
	return true;
}

/* A file goes from the host to the helper, which decides whether it got all of it. */
static void pass(struct child *c, uint64_t size, const char *what)
{
	uint64_t at = 0;
	bool ok = true;

	text[0] = 0;
	while (ok && at < size) {
		size_t n = size - at < DATA_MAX ? size - at : DATA_MAX;

		if (!fetch(data, n)) {
			finish(c);
			return;
		}
		ok = feed(c, data, n);
		at += n;
	}
	ok = finish(c) && ok;
	if (stopped())
		return;
	if (ok)
		send_frame(OK, text, strlen(text));
	else
		failed(what);
}

/* The helper checks the signature, and all that is signed, before it writes anything */
static void do_image(const char *size_word)
{
	struct child c;
	uint64_t size;

	if (!number(size_word, &size) || !size || size > IMAGE_MAX) {
		answer(ERR, "protocol An image has at most %llu bytes.", IMAGE_MAX);
		return;
	}
	if (spawn(&c, true, true, "image", size_word, NULL, NULL))
		pass(&c, size, "The image could not be written.");
	else
		answer(ERR, "helper The image could not be written.");
}

/*
 * One region, or without id the partition table. The backup's list comes first and stays in memory: the helper checks
 * the headset's name and the data's sums against it, and nothing here or on the PC does so in its place.
 */
static void do_restore(const char *id, const char *list_word, const char *size_word)
{
	char path[32];
	uint64_t size, n;
	struct child c;
	int fd;

	if ((id && !place(id)) || !number(list_word, &n) || !n || n > sizeof(listed) || !number(size_word, &size) || !size) {
		answer(ERR, "protocol This needs the list's size and the data's, and restore a partition.");
		return;
	}
	if (!fetch(listed, n))
		return;
	fd = memfd_create("list", 0);
	if (fd < 0 || write(fd, listed, n) != (ssize_t)n) {
		answer(ERR, "helper There is no memory for the list.");
	} else {
		snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
		if (spawn(&c, true, true, id ? "restore" : "restore-table", id ? id : path, id ? path : NULL, NULL))
			pass(&c, size, "It could not be written.");
		else
			answer(ERR, "helper It could not be written.");
	}
	shut(&fd);
}

static void do_report(void)
{
	struct child c;
	uint64_t at = 0;
	ssize_t n;

	if (!spawn(&c, false, false, "report", NULL, NULL, NULL)) {
		answer(ERR, "helper There is no report.");
		return;
	}
	for (;;) {
		struct pollfd p = { c.out, POLLIN, 0 };

		if (stopped())
			break;
		if (poll(&p, 1, WAIT_S * 1000) <= 0) {
			answer(INFO, "wait");
			continue;
		}
		n = read(c.out, data, sizeof(data));
		if (n <= 0 || !send_frame(DATA, data, n))
			break;
		at += n;
	}
	if (finish(&c) && at)
		answer(OK, "%llu", (unsigned long long)at);
	else if (!stopped())
		answer(ERR, "helper The report could not be made.");
}

/* Requests without data: the helper's answer is the answer. */
static void simple(bool writes, const char *a, const char *b, const char *d, const char *what)
{
	struct child c;

	text[0] = 0;
	if (!spawn(&c, writes, false, a, b, d, NULL) || !finish(&c))
		failed(what);
	else
		send_frame(OK, text, strlen(text));
}

/* Whether the headset waits for the PC to take the recovery key */
static bool key_waits(void)
{
	char path[300];

	snprintf(path, sizeof(path), "%s", KEY_FILE);
	if (files)
		snprintf(path, sizeof(path), "%s/recovery-key", files);
	return !installer && !access(path, F_OK);
}

static void hello(char **w, int n)
{
	if (n != 3 || !hex(w[2], 16)) {
		answer(ERR, "protocol hello needs a version and 16 hex digits.");
		return;
	}
	token[0] = 0;
	if (strcmp(w[1], VERSION)) {
		answer(ERR, "version %s This headset speaks version " VERSION ".", w[2]);
		return;
	}
	random_hex(token);
	answer(OK, "%s oqvr-usb " VERSION " %s role=%s writes=%s%s%s%s", w[2], token, installer ? "installer" : "system",
	       files ? "open" : "closed", key_waits() ? " recovery-key=waiting" : "", *about ? " " : "", about);
}

static void request(char *line)
{
	static const struct {
		const char *name;
		int words;
		bool installer, system, writes;
	} verbs[] = {
		{ "list", 0, true, false, false }, { "read", 3, true, false, false }, { "table", 0, true, false, false },
		{ "plan", 0, true, false, false }, { "make-room", 2, true, false, true }, { "stock", 1, true, false, true },
		{ "repair", 0, true, false, true }, { "restore", 3, true, false, true }, { "restore-table", 2, true, false, true },
		{ "image", 1, true, true, true }, { "report", 0, true, true, false }, { "restart", 1, true, true, false },
		{ "recovery-key", 0, false, true, false },
	};
	char *w[6] = { 0 };
	int n = 0;
	size_t i;

	for (char *p = line; *p; p++)
		if (*p < ' ' || *p > '~')
			goto bad;
	for (char *p = line; p;) {
		if (n == 6 || !*p || *p == ' ')
			goto bad;
		w[n++] = strsep(&p, " ");
	}
	if (is_locked()) {
		refuse_locked();
		return;
	}
	if (!strcmp(w[0], "hello")) {
		hello(w, n);
		return;
	}
	if (n < 2 || !token[0] || strcmp(w[0], token)) {
		answer(ERR, "token Another program has used the headset. Connect again.");
		return;
	}
	for (i = 0; i < sizeof(verbs) / sizeof(*verbs) && strcmp(verbs[i].name, w[1]); i++)
		;
	if (i == sizeof(verbs) / sizeof(*verbs) || verbs[i].words != n - 2)
		goto bad;
	if (installer ? !verbs[i].installer : !verbs[i].system) {
		answer(ERR, "role Only the %s can do this.", installer ? "installed Linux" : "installer");
		return;
	}
	if (verbs[i].writes && !files) {
		answer(ERR, "closed This version cannot write to the headset.");
		return;
	}
	if (verbs[i].writes && !battery_enough())
		return;
	switch (i) {
	case 0:
		simple(false, "list", NULL, NULL, "The partitions could not be listed.");
		return;
	case 1:
		do_read(w[2], w[3], w[4]);
		return;
	case 2:
		simple(false, "table", NULL, NULL, "The partition table could not be read.");
		return;
	case 3:
		simple(false, "plan", NULL, NULL, "There is no plan for this headset.");
		return;
	case 4:
		if ((strspn(w[2], "0123456789") != strlen(w[2]) || strlen(w[2]) > 3) && strcmp(w[2], "max"))
			goto bad;
		if (!hex(w[3], 64))
			goto bad;
		if (backup_made())
			simple(true, "make-room", w[2], w[3], "The storage could not be divided.");
		return;
	case 5:
		if (!hex(w[2], 64))
			goto bad;
		simple(true, "stock", w[2], NULL, "The storage could not be given back.");
		return;
	case 6:
		simple(true, "repair", NULL, NULL, "The table could not be repaired.");
		return;
	case 7:
		do_restore(w[2], w[3], w[4]);
		return;
	case 8:
		do_restore(NULL, w[2], w[3]);
		return;
	case 9:
		do_image(w[2]);
		return;
	case 10:
		do_report();
		return;
	case 11:
		if (strcmp(w[2], "android") && strcmp(w[2], "linux")) {
			answer(ERR, "protocol restart needs android or linux.");
		} else {
			answer(OK, "restarting");
			usleep(500000);		/* the answer reaches the host first */
			broken = true;
			run(true, "restart", w[2], "The headset could not be restarted.");
		}
		return;
	case 12: {
		struct child c;

		/* Fixed words when it fails, as failed() logs what the helper said: here that can be the key */
		text[0] = 0;
		if (spawn(&c, false, false, "recovery-key", NULL, NULL, NULL) && finish(&c))
			send_frame(OK, text, strlen(text));
		else
			answer(ERR, "helper The headset does not show its recovery key now.");
		explicit_bzero(text, sizeof(text));
		return;
	}
	}
bad:
	answer(ERR, "protocol This request is not known here.");
}

static void session(void)
{
	char line[REQUEST_MAX + 1];
	struct frame f;

	token[0] = 0;
	broken = false;
	while (get(&f, sizeof(f))) {
		uint32_t n = le32toh(f.length);

		if (le32toh(f.magic) != MAGIC || le32toh(f.type) != REQUEST || !n || n > REQUEST_MAX || f.zero) {
			answer(ERR, "protocol This is not a request.");
			return;		/* nothing more is read until the host resets the link */
		}
		if (!get(line, n))
			return;
		line[n] = 0;
		if (strlen(line) != n)
			line[0] = 0;
		busy = true;
		last = now();
		if (!over)
			request(line);
		last = now();
		busy = false;
		if (over)
			return;
	}
}

/* The charger's own word, `input no` in its status: the cable gives no power. False without the file or that word */
static bool no_power(void)
{
	char line[128];
	bool none = false;
	FILE *f = fopen(cable, "re");

	if (!f)
		return false;
	while (!none && fgets(line, sizeof(line), f))
		none = !strcmp(line, "input no\n");
	fclose(f);
	return none;
}

/*
 * True once the cable has been out for UNPLUGGED_S. The headset's USB controller does not see it go, only that the bus is
 * quiet, as when the PC sleeps: it is set up as if there always were power. The charger tells the two apart.
 */
static bool cable_out(void)
{
	static double looked, since;
	double t = now(), u = unplugged;

	if (cable && t - looked >= 1) {
		bool linked;

		looked = t;
		pthread_mutex_lock(&lock);
		linked = plugged;
		pthread_mutex_unlock(&lock);
		if (!linked || !no_power())
			since = 0;
		else if (!since)
			since = t;
	}
	return (u > 0 && t - u > UNPLUGGED_S) || (since > 0 && t - since > UNPLUGGED_S);
}

/*
 * In Linux this program runs while the user has it switched on in the headset. It ends by itself when the cable is out,
 * when the headset is locked, and when no request has come for an hour. A request that has begun is finished first,
 * but without a cable its transfer is cut off: it would wait for the next PC.
 */
static void *watch(void *idle)
{
	const char *why = NULL;

	while (!why) {
		usleep(200000);
		if (is_locked())
			why = "the headset is locked";
		else if (cable_out())
			why = "the cable is out";
		else if (!busy && now() - last > *(double *)idle)
			why = "no request for too long";
	}
	over = true;
	for (bool cut = false; busy; usleep(20000)) {
		if (!cable_out())
			continue;
		if (!cut)
			atomic_fetch_add(&want, 1);
		cut = true;
		pthread_kill(server, SIGUSR1);
	}
	say("ended: %s", why);
	_exit(0);
}

/* ---- FunctionFS -------------------------------------------------------------------------------------------------- */
#define RESET_REQUEST	1	/* vendor request to the interface, no data */
#define U16(x)		((x) & 0xff), ((x) >> 8)
#define U32(x)		U16((x) & 0xffff), U16((uint32_t)(x) >> 16)
#define INTERFACE	9, USB_DT_INTERFACE, 0, 0, 2, 0xff, 'O', 'Q', 1
#define BULK(at, size)	7, USB_DT_ENDPOINT, (at), USB_ENDPOINT_XFER_BULK, U16(size), 0
#define COMPANION	6, USB_DT_SS_ENDPOINT_COMP, 0, 0, 0, 0
#define GUID		"{6f3e1f0c-3c55-4d0b-9f0e-6f7176722d31}"	/* ours, for programs on Windows to find it by */

static uint8_t descriptors[] = {
	U32(FUNCTIONFS_DESCRIPTORS_MAGIC_V2), U32(0),	/* the length, set in serve_usb() */
	U32(FUNCTIONFS_HAS_FS_DESC | FUNCTIONFS_HAS_HS_DESC | FUNCTIONFS_HAS_SS_DESC | FUNCTIONFS_HAS_MS_OS_DESC),
	U32(3), U32(3), U32(5), U32(2),
	INTERFACE, BULK(USB_DIR_IN | 1, 64), BULK(USB_DIR_OUT | 2, 64),
	INTERFACE, BULK(USB_DIR_IN | 1, 512), BULK(USB_DIR_OUT | 2, 512),
	INTERFACE, BULK(USB_DIR_IN | 1, 1024), COMPANION, BULK(USB_DIR_OUT | 2, 1024), COMPANION,
	/* Microsoft OS 1.0: Windows then uses its own WinUSB driver, which the browser needs */
	0, U32(11 + 24), U16(0x100), U16(4), 1, 0,
	0, 1, 'W', 'I', 'N', 'U', 'S', 'B', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, U32(11 + 73), U16(0x100), U16(5), U16(1),
	U32(73), U32(1), U16(20), 'D', 'e', 'v', 'i', 'c', 'e', 'I', 'n', 't', 'e', 'r', 'f', 'a', 'c', 'e', 'G', 'U', 'I', 'D', 0,
	U32(sizeof(GUID)),	/* and the text itself, by serve_usb() */
};
static const uint8_t strings[] = {
	U32(FUNCTIONFS_STRINGS_MAGIC), U32(16 + 2 + 5), U32(1), U32(1), U16(0x409), 'O', 'Q', 'V', 'R', 0,
};

static int open_in(const char *dir, const char *name)
{
	char path[300];
	int fd;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		die(path);
	return fd;
}

static void on_signal(int sig)
{
	(void)sig;	/* only interrupts a transfer */
}

static void *worker(void *arg)
{
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&lock);
		while (!plugged || current == atomic_load(&want))
			pthread_cond_wait(&changed, &lock);
		current = atomic_load(&want);
		pthread_mutex_unlock(&lock);
		ioctl(in_fd, FUNCTIONFS_FIFO_FLUSH);
		ioctl(out_fd, FUNCTIONFS_FIFO_FLUSH);
		pthread_mutex_lock(&lock);
		pthread_cond_broadcast(&changed);
		pthread_mutex_unlock(&lock);
		session();
	}
	return NULL;
}

/* The worker leaves its session: true once it has begun the new one, false if a write keeps it. */
static bool restart_session(void)
{
	unsigned int to = atomic_load(&want) + 1;
	double end = now() + RESET_S;
	bool done;

	pthread_mutex_lock(&lock);
	atomic_store(&want, to);
	pthread_cond_broadcast(&changed);
	while (!(done = current == to || !plugged) && now() < end) {
		struct timespec t;

		pthread_kill(server, SIGUSR1);
		clock_gettime(CLOCK_REALTIME, &t);
		t.tv_nsec += 10000000;
		if (t.tv_nsec >= 1000000000) {
			t.tv_nsec -= 1000000000;
			t.tv_sec++;
		}
		pthread_cond_timedwait(&changed, &lock, &t);
	}
	pthread_mutex_unlock(&lock);
	return done;
}

static _Noreturn void serve_usb(const char *dir)
{
	uint8_t all[sizeof(descriptors) + sizeof(GUID)];
	struct usb_functionfs_event ev;
	uint32_t n = htole32(sizeof(all));
	int ep0 = open_in(dir, "ep0");

	memcpy(all, descriptors, sizeof(descriptors));
	memcpy(all + sizeof(descriptors), GUID, sizeof(GUID));
	memcpy(all + 4, &n, 4);
	if (write(ep0, all, sizeof(all)) != sizeof(all))
		die("the descriptors were refused");
	if (write(ep0, strings, sizeof(strings)) != sizeof(strings))
		die("the name was refused");
	out_fd = open_in(dir, "ep1");
	in_fd = open_in(dir, "ep2");
	if (pthread_create(&server, NULL, worker, NULL))
		die("thread");
	for (;;) {
		ssize_t r = read(ep0, &ev, sizeof(ev));

		if (r < 0 && errno == EINTR)
			continue;
		if (r != sizeof(ev))
			die("ep0");
		switch (ev.type) {
		case FUNCTIONFS_ENABLE:
		case FUNCTIONFS_DISABLE:
		case FUNCTIONFS_UNBIND:
			say(ev.type == FUNCTIONFS_ENABLE ? "connected" : "disconnected");
			pthread_mutex_lock(&lock);
			if (ev.type == FUNCTIONFS_ENABLE)
				unplugged = 0;
			else if (plugged)
				unplugged = now();
			plugged = ev.type == FUNCTIONFS_ENABLE;
			pthread_mutex_unlock(&lock);
			restart_session();
			break;
		case FUNCTIONFS_SETUP:
			/* A transfer in the wrong direction is how FunctionFS refuses a request */
			if (ev.u.setup.bRequestType & USB_DIR_IN)
				r = read(ep0, &n, 0);
			else if (ev.u.setup.bRequestType == (USB_TYPE_VENDOR | USB_RECIP_INTERFACE) &&
				 ev.u.setup.bRequest == RESET_REQUEST && !ev.u.setup.wLength && restart_session())
				r = read(ep0, &n, 0);
			else
				r = write(ep0, &n, 0);
			break;
		}
	}
}

static _Noreturn void serve_socket(const char *path)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);

	if (s < 0 || strlen(path) >= sizeof(a.sun_path))
		die(path);
	strcpy(a.sun_path, path);
	on_socket = true;
	unlink(path);
	if (bind(s, (struct sockaddr *)&a, sizeof(a)) || listen(s, 4))
		die(path);
	for (;;) {
		in_fd = out_fd = accept4(s, NULL, NULL, SOCK_CLOEXEC);
		if (in_fd < 0)
			die("accept");
		session();
		close(in_fd);
	}
}

int main(int argc, char **argv)
{
	const char *role = NULL, *ffs = NULL, *path = NULL, *idle_word = NULL;
	static double idle = IDLE_S;
	pthread_t watcher;
	struct sigaction sa = { .sa_handler = on_signal };	/* no SA_RESTART */
	struct stat st;
	struct { const char *name, **value; } opts[] = {
		{ "--role", &role }, { "--helper", &helper }, { "--ffs", &ffs }, { "--socket", &path },
		{ "--about", &about }, { "--locked", &locked }, { "--battery", &battery }, { "--files", &files },
		{ "--idle", &idle_word }, { "--cable", &cable },
	};

	for (int i = 1; i < argc; i += 2) {
		size_t o = 0;

		while (o < sizeof(opts) / sizeof(*opts) && strcmp(argv[i], opts[o].name))
			o++;
		if (o == sizeof(opts) / sizeof(*opts) || i + 1 == argc) {
			say("unknown or incomplete: %s", argv[i]);
			return 2;
		}
		*opts[o].value = argv[i + 1];
	}
	if (!role || (strcmp(role, "installer") && strcmp(role, "system")) || !helper || !ffs == !path || strlen(about) > 200) {
		say("needs --role installer|system, --helper, and --ffs or --socket");
		return 2;
	}
	installer = !strcmp(role, "installer");
	unsetenv("OQVR_FILES");
	if (files) {
		if (stat(files, &st) || !S_ISDIR(st.st_mode)) {
			say("--files %s is not a directory", files);
			return 2;
		}
		setenv("OQVR_FILES", files, 1);
	}
	signal(SIGPIPE, SIG_IGN);
	sigaction(SIGUSR1, &sa, NULL);
	last = now();
	if (idle_word)
		idle = atof(idle_word);
	if (!installer && pthread_create(&watcher, NULL, watch, &idle))
		die("thread");
	if (ffs)
		serve_usb(ffs);
	serve_socket(path);
}
