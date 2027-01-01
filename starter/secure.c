// SPDX-License-Identifier: GPL-3.0-or-later
// The loader (../loader) and its helper ion_secmap, for the kernel this program runs on.
//
// The image holds the loaders built for that kernel's release, each in a folder of its own. Kernels of one release can still
// differ: the kernel refuses a loader of another group, and the loader checks itself. Only a loader that has the
// self-check mode is ever given the jump's parameters.
#include "starter.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#define LIB "/lib/starter"
#define INPUTS "image=" STAGE "/qkx-Image initrd=" STAGE "/qkx-initramfs dtb=" STAGE "/qkx-boot.dtb "

// Loads a module and returns its answer (0 or an errno), with the kernel log's lines since in LOG. false in *WHOLE: lines
// were lost.
static int run_module(const char *path, const char *params, struct buf *log, bool *whole)
{
	int ko = open(path, O_RDONLY | O_CLOEXEC), rc, fd = open(P("/dev/kmsg"), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	FILE *f = open_memstream((char **)&log->p, &log->n);
	char rec[8192];
	ssize_t n;

	*whole = fd >= 0 && ko >= 0;
	if (fd >= 0)
		lseek(fd, 0, SEEK_END);
#ifdef STARTER_TEST
	if (getenv("STARTER_INSMOD")) {
		char cmd[2048], line[512];
		FILE *p;

		snprintf(cmd, sizeof cmd, "%s '%s' '%s'", getenv("STARTER_INSMOD"), path, params);
		p = popen(cmd, "r");
		while (p && fgets(line, sizeof line, p))
			fputs(line, f);
		rc = p ? pclose(p) >> 8 : EIO;
		*whole = true;
	} else
#endif
	rc = !*whole ? EIO : syscall(SYS_finit_module, ko, params, 0) ? errno : 0;
	while (fd >= 0) {
		char *text, *end;

		n = read(fd, rec, sizeof rec - 1);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 && errno == EPIPE) {
			*whole = false;
			continue;
		}
		if (n <= 0)
			break;
		rec[n] = 0;
		text = strchr(rec, ';');
		end = text ? strchr(text, '\n') : NULL;
		if (end)
			end[1] = 0, fputs(text + 1, f);
	}
	fclose(f);
	if (fd >= 0)
		close(fd);
	if (ko >= 0)
		close(ko);
	return rc;
}

static bool loaded(const char *name) { return !access(P("/sys/module/%s", name), F_OK); }
static void unload(const char *name) { syscall(SYS_delete_module, name, O_NONBLOCK); }

// The text after the last KEY in the log, one line of it.
static bool last(const struct buf *log, const char *key, char *out, size_t n)
{
	const char *s = (char *)log->p, *hit = NULL;

	while (s && (s = strstr(s, key)))
		hit = s += strlen(key);
	snprintf(out, n, "%.*s", hit ? (int)strcspn(hit, "\n") : 0, hit ? hit : "");
	return hit;
}

static int by_name(const struct dirent **a, const struct dirent **b) { return strcmp((*a)->d_name, (*b)->d_name); }

void loaders_each(bool (*f)(const char *, void *), void *arg)
{
	struct dirent **e;
	int n = scandir(P(LIB "/loaders"), &e, NULL, by_name);
	bool stop = false;

	for (int i = 0; i < n; i++) {
		char dir[512];

		snprintf(dir, sizeof dir, "%s/%.200s", P(LIB "/loaders"), e[i]->d_name);
		if (e[i]->d_name[0] != '.' && !stop)
			stop = f(dir, arg);
		free(e[i]);
	}
	if (n >= 0)
		free(e);
}

// The jump's parameters, as the app's: one line, from the app's own file. execute=1 is in it.
static bool params(char *out, size_t n, const char *more)
{
	char line[1024];

	read_line(P(LIB "/loader-params.txt"), line, sizeof line);
	return *line && !strstr(line, "selfcheck_only") && !strstr(line, "handoff") &&
	       (size_t)snprintf(out, n, INPUTS "%s%s", line, more) < n;
}

static bool has_param(const struct buf *ko, const char *text)
{
	return memmem(ko->p, ko->n, text, strlen(text) + 1);
}

const char *loader_check(const char *dir)
{
	static char why[400];
	char path[600], line[2048], result[64], reason[300], verdict[200];
	struct buf ko, log;
	bool whole, able;
	int rc;

	snprintf(path, sizeof path, "%s/quest_kexec.ko", dir);
	if (!read_all(path, 16 << 20, &ko))
		return "the loader cannot be read";
	able = has_param(&ko, "parmtype=selfcheck_only:bool");
	free(ko.p);
	if (!able)              // the kernel ignores a parameter a module lacks: the jump would be for real
		return "this loader has no self-check";
	if (loaded("quest_kexec"))
		return "a loader is loaded already";
	if (!params(line, sizeof line, " selfcheck_only=1"))
		return "the loader's parameters are missing";
	rc = run_module(path, line, &log, &whole);
	last(&log, "quest_kexec: selfcheck returned ", result, sizeof result);
	last(&log, "quest_kexec: selfcheck: refused: ", reason, sizeof reason);
	last(&log, "quest_kexec: selfcheck: release ", verdict, sizeof verdict);
	free(log.p);
	if (!rc || loaded("quest_kexec")) {
		unload("quest_kexec");
		return "the loader stayed loaded";
	}
	if (rc == ECANCELED && !strcmp(result, "0")) {
		say("loader %s: passed; %s", strrchr(dir, '/') + 1, verdict);
		return NULL;
	}
	if (*result)
		snprintf(why, sizeof why, "the loader refused this kernel (%s): %s", result, reason);
	else if (!whole)
		snprintf(why, sizeof why, "the loader's answer was lost (%s)", strerror(rc));
	else
		snprintf(why, sizeof why, "the kernel refused this loader (%s)", strerror(rc));
	return why;
}

struct pick { char *dir; size_t n; bool found; const char *why; };
static bool pick(const char *dir, void *arg)
{
	struct pick *p = arg;
	const char *why = loader_check(dir);

	if (why) {
		say("loader %s: %s", strrchr(dir, '/') + 1, why);
		p->why = "no loader in this image fits the kernel";
		return false;
	}
	snprintf(p->dir, p->n, "%s", dir);
	p->found = true;
	return true;
}

const char *loader_pick(char *dir, size_t n)
{
	struct pick p = { dir, n, false, "the image has no loader" };

	loaders_each(pick, &p);
	return p.found ? NULL : p.why;
}

static bool push(struct ranges *r, const char *s)
{
	unsigned long long lo, hi;

	if (sscanf(s, "0x%llx-0x%llx", &lo, &hi) != 2 || hi <= lo || hi > 1ull << 40)
		return false;
	if (!(r->n % 64) && !(r->v = realloc(r->v, (r->n + 64) * sizeof *r->v)))
		return false;
	r->v[r->n++] = (struct range){ lo, hi };
	return true;
}

// ion_secmap prints each range, then the total in KiB; the pools, then their number. An empty list is an answer only with
// that total (0 KiB): "none" and "not read" are never the same here.
const char *secure_list(const char *dir, struct secure *s)
{
	static char why[300];
	char path[600], reason[200], *line, *next;
	unsigned long long sum = 0, total = 0;
	int begins = 0, pools = -1, rc;
	bool whole, done = false;
	struct buf log;

	*s = (struct secure){ 0 };
	if (loaded("ion_secmap"))
		return "the secure memory was not read: the helper is loaded already";
	snprintf(path, sizeof path, "%s/ion_secmap.ko", dir);
	rc = run_module(path, "", &log, &whole);
	if (!rc || loaded("ion_secmap")) {
		unload("ion_secmap");
		free(log.p);
		return "the secure memory was not read: the helper stayed loaded";
	}
	last(&log, "ionsec: refused: ", reason, sizeof reason);
	snprintf(why, sizeof why, "the secure memory was not read: %s", *reason ? reason :
		 !whole ? "the kernel log was cut" : strerror(rc));
	for (line = (char *)log.p; line && *line; line = next) {
		const char *t;

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		if (!(t = strstr(line, "ionsec: ")))
			continue;
		t += 8;
		if (!strcmp(t, "begin"))
			begins++;
		else if (!strncmp(t, "0x", 2) && !done) {
			if (!push(&s->ranges, t))
				begins = 99;
			else
				sum += s->ranges.v[s->ranges.n - 1].hi - s->ranges.v[s->ranges.n - 1].lo;
		} else if (sscanf(t, "total %llu KiB", &total) == 1)
			done = true;
		else if (sscanf(t, "pools %d", &pools) == 1)
			;
		else if (!strncmp(t, "pool ", 5) && (!(t = strchr(t + 5, ' ')) || !push(&s->pools, t + 1)))
			begins = 99;
	}
	free(log.p);
	if (begins != 1 || !done || !whole || *reason)
		return why;
	if (sum >> 10 != total || pools != s->pools.n) {
		snprintf(why, sizeof why, "the secure memory's list is not whole: %llu of %llu KiB, %d of %d pools",
			 sum >> 10, total, s->pools.n, pools);
		return why;
	}
	return NULL;
}

const char *loader_jump(const char *dir)
{
	char path[600], line[2048];
	struct buf log;
	bool whole;

	if (!params(line, sizeof line, ""))
		return "the loader's parameters are missing";
	snprintf(path, sizeof path, "%s/quest_kexec.ko", dir);
	run_module(path, line, &log, &whole);           // does not return when the jump happens
	fprintf(stderr, "%s", log.p ? (char *)log.p : "");
	free(log.p);
	unload("quest_kexec");
	return "the loader came back without a jump";
}
