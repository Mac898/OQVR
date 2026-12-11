// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-sleepd: the power key as a soft sleep / wake switch for the Quest 2 mainline userspace.
 *
 * Reads key events from the power key's input device (found by name in /proc/bus/input/devices,
 * default "pm8941_pwrkey", or given with --dev) and runs a hook program with one argument:
 *
 *   short press (released within --short-max-ms)  -> HOOK sleep   (when awake)
 *                                                  -> HOOK wake    (when asleep)
 *   press released between --return-min-ms and --return-max-ms (default 3 to 6 s; no window may reach past
 *   6 s; --no-return turns it off)
 *                                                  -> creates --return-file (the init's return request; its one line
 *                                                     "power key held N ms (the return hold)" is the reason)
 *   while the key is held inside that window       -> --cue-file holds "return" (the init's LED worker blinks
 *                                                     the status LED green fast): the sign that releasing now
 *                                                     returns; removed at the window's end and on release;
 *                                                     and, when the window opens while awake, HOOK cue (the
 *                                                     in-headset sign: the hook blinks the display once)
 *   any other press length                         -> logged, nothing done: a long press belongs to the
 *                                                     PMIC's own reset, never to this program
 *   volume keys, key repeat                        -> logged or ignored, nothing done
 *   the file --state-dir/request holding "sleep"  -> as a short press while awake (the menus' Sleep, written by
 *                                                     oqvr-menud); ignored otherwise; the file is removed either way
 *
 * The daemon itself never writes to a device: it opens the input device read-only, writes only its own
 * state file under --state-dir, the cue file and (if enabled) the return request file, and runs the hook. Everything
 * a sleep or wake does lives in the hook. --observe runs no hook and creates no file except the state
 * file: it only logs what it would do. The hook gets OQVR_SLEEP_DAEMON_PID (this daemon, which the hook's guard watches
 * while asleep) and OQVR_SLEEP_DIR (--state-dir) in its environment.
 *
 * Rules:
 *   - durations come from the kernel's event timestamps, not the wall clock;
 *   - one hook at a time; a press while a hook runs is logged and dropped;
 *   - presses closer than --gap-ms to the last action are dropped (key bounce, double presses);
 *   - a hook that runs longer than --hook-max-s gets SIGTERM (its process group), then SIGKILL 5 s later,
 *     and counts as failed;
 *   - a failed sleep runs the wake hook at once (put back what the sleep changed);
 *   - a failed cue runs HOOK resume at once (the display lit again);
 *   - a failed wake leaves the state "awake (wake failed)": the next short press runs wake again;
 *   - asleep, the mark --state-dir/asleep that the sleep hook left gone (its guard resumed on the init's
 *     request): the daemon counts as awake again, so the next short press sleeps;
 *   - on SIGTERM/SIGINT while asleep, HOOK resume runs (bounded) before the daemon exits, so the headset is
 *     never left asleep without its switch; if the daemon dies otherwise, the hook's guard resumes.
 *
 * oqvr-sleepd --vt blank|unblank|state [--vt-dev PATH] (a one-shot helper for the hook, not the daemon): the text
 * console's blank through TIOCLINUX on /dev/tty0. blank (TIOCL_BLANKSCREEN) is the console's DPMS off: the DRM
 * console powers the panel and the display pipeline down; unblank (TIOCL_UNBLANKSCREEN) powers them up again;
 * state (TIOCL_BLANKEDSCREEN) only reads and prints "blanked" or "unblanked". Exit 0 done, 1 the ioctl failed.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/tiocl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define NAME_DEFAULT "pm8941_pwrkey"
#define DEVICES_DEFAULT "/proc/bus/input/devices"
#define DEVDIR_DEFAULT "/dev/input"
#define STATE_DEFAULT "/tmp/oqvr/sleep"
#define RETURN_DEFAULT "/tmp/oqvr/boot-return"
#define CUE_DEFAULT "/tmp/oqvr/led-cue"
/*
 * The power key held alone ends in the PMIC's hard reset (KPDPWR S2, enabled) at about 12.3 s at the latest
 * (S1 10.256 s + S2 2 s), possibly sooner with the PMIC's power-on timers. The return window ends at 6 s, half
 * of that bound: no accepted window may reach past RETURN_MAX_LIMIT, so nobody is asked to hold the key longer.
 */
#define RETURN_MIN_DEFAULT 3000
#define RETURN_MAX_DEFAULT 6000
#define RETURN_MAX_LIMIT 6000

enum press { PRESS_SHORT, PRESS_RETURN, PRESS_LONG };
enum state { ST_AWAKE, ST_SLEEPING, ST_ASLEEP, ST_WAKING };

static const char *state_name[] = { "awake", "sleeping", "asleep", "waking" };

struct cfg {
	const char *dev;
	const char *name;
	const char *devices;
	const char *devdir;
	const char *hook;
	const char *state_dir;
	const char *return_file;
	const char *cue_file;
	long short_max_ms;
	long return_min_ms;
	long return_max_ms;
	long gap_ms;
	long hook_max_s;
	long seconds;
	int observe;
	int exit_on_eof;
};

struct daemon {
	struct cfg c;
	enum state st;
	int wake_failed;
	int64_t press_us;       /* kernel time of the last press, -1 if none pending */
	double press_mono;      /* monotonic s when that press was read */
	int cue;                /* 0 none, 1 shown, 2 window passed while held */
	int64_t last_action_us; /* kernel time of the last action taken, INT64_MIN/2 if none */
	unsigned presses;
	pid_t hook_pid;
	const char *hook_arg;
	double hook_start;      /* monotonic s */
	int hook_termed;
	double hook_term_at;
	int pending_restore;    /* a failed sleep: run wake next */
	int pending_resume;     /* a failed cue: run resume next */
	int marked;             /* the sleep hook left its mark state_dir/asleep */
	char last[96];
};

static volatile sig_atomic_t g_stop;

static double mono_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void say(const char *fmt, ...)
{
	va_list ap;
	printf("oqvr-sleepd: [%.1f] ", mono_s());
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

/* The press class of a key held for dur_ms. Pure. */
static enum press classify(const struct cfg *c, long dur_ms)
{
	if (dur_ms < c->short_max_ms)
		return PRESS_SHORT;
	if (c->return_min_ms > 0 && dur_ms >= c->return_min_ms && dur_ms <= c->return_max_ms)
		return PRESS_RETURN;
	return PRESS_LONG;
}

static void write_state(struct daemon *d)
{
	char path[512], tmp[520];
	FILE *f;

	snprintf(path, sizeof(path), "%s/state", d->c.state_dir);
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	f = fopen(tmp, "w");
	if (!f)
		return;
	fprintf(f, "state=%s%s mode=%s presses=%u last=%s\n", state_name[d->st],
		d->wake_failed ? " (wake failed)" : "", d->c.observe ? "observe" : "active", d->presses,
		d->last[0] ? d->last : "none");
	if (fclose(f) == 0)
		rename(tmp, path);
}

static void set_state(struct daemon *d, enum state st, const char *what)
{
	d->st = st;
	snprintf(d->last, sizeof(d->last), "%s", what);
	write_state(d);
}

static int start_hook(struct daemon *d, const char *arg)
{
	pid_t pid;

	if (d->c.observe) {
		say("observe: would run the hook: %s", arg);
		return -1;
	}
	pid = fork();
	if (pid < 0) {
		say("hook %s: fork failed: %s", arg, strerror(errno));
		return -1;
	}
	if (pid == 0) {
		char pid[24];

		setpgid(0, 0);
		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		snprintf(pid, sizeof(pid), "%d", (int)getppid());
		setenv("OQVR_SLEEP_DAEMON_PID", pid, 1);
		setenv("OQVR_SLEEP_DIR", d->c.state_dir, 1);
		execl(d->c.hook, d->c.hook, arg, (char *)NULL);
		fprintf(stderr, "oqvr-sleepd: exec %s: %s\n", d->c.hook, strerror(errno));
		_exit(127);
	}
	setpgid(pid, pid);
	d->hook_pid = pid;
	d->hook_arg = arg;
	d->hook_start = mono_s();
	d->hook_termed = 0;
	say("hook %s started (pid %d)", arg, (int)pid);
	return 0;
}

/* After a hook ends (rc = exit code, or 128 + signal). */
static int marked_asleep(const struct daemon *d);

static void hook_done(struct daemon *d, int rc)
{
	const char *arg = d->hook_arg;

	d->hook_pid = 0;
	d->hook_arg = NULL;
	say("hook %s ended rc=%d after %.1f s", arg, rc, mono_s() - d->hook_start);
	if (!strcmp(arg, "sleep")) {
		if (rc == 0) {
			d->marked = marked_asleep(d);
			set_state(d, ST_ASLEEP, "sleep ok");
		} else {
			say("sleep failed: running wake to put back what it changed");
			set_state(d, ST_WAKING, "sleep failed");
			d->pending_restore = 1;
		}
	} else if (!strcmp(arg, "cue")) {
		if (rc != 0) {
			say("cue failed: running resume (the display lit again)");
			d->pending_resume = 1;
		}
	} else {
		if (rc == 0) {
			d->wake_failed = 0;
			set_state(d, ST_AWAKE, d->pending_restore ? "restored after a failed sleep" :
				  !strcmp(arg, "resume") ? "resume ok" : "wake ok");
		} else {
			d->wake_failed = 1;
			say("wake failed: the state stays as the hook left it; the safety monitor and the way back "
			    "to Android do not depend on this program; a short press runs wake again");
			set_state(d, ST_AWAKE, "wake failed");
		}
		d->pending_restore = 0;
		d->pending_resume = 0;
	}
}

static void reap(struct daemon *d)
{
	int status;
	pid_t r;

	if (!d->hook_pid)
		return;
	r = waitpid(d->hook_pid, &status, WNOHANG);
	if (r == d->hook_pid) {
		int rc = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
		if (d->hook_termed && rc == 0)
			rc = 124;
		hook_done(d, rc);
	} else if (r < 0 && errno == ECHILD) {
		hook_done(d, 127);
	} else {
		double now = mono_s();
		if (!d->hook_termed && now - d->hook_start > d->c.hook_max_s) {
			say("hook %s still running after %ld s: SIGTERM", d->hook_arg, d->c.hook_max_s);
			kill(-d->hook_pid, SIGTERM);
			d->hook_termed = 1;
			d->hook_term_at = now;
		} else if (d->hook_termed && now - d->hook_term_at > 5.0) {
			say("hook %s ignored SIGTERM: SIGKILL", d->hook_arg);
			kill(-d->hook_pid, SIGKILL);
			d->hook_term_at = now + 1e9;
		}
	}
	if (!d->hook_pid && d->pending_restore) {
		if (start_hook(d, "wake") != 0)
			hook_done(d, 127);
	} else if (!d->hook_pid && d->pending_resume) {
		d->pending_resume = 0;
		if (start_hook(d, "resume") != 0)
			say("resume did not start");
	}
}

/* 1 if the hook's mark (state_dir/asleep) exists. */
static int marked_asleep(const struct daemon *d)
{
	char path[512];

	snprintf(path, sizeof(path), "%s/asleep", d->c.state_dir);
	return access(path, F_OK) == 0;
}

/* The request file's one line: who asked and why, which the init puts into the return's reason (pmsg), for the app. */
static void request_return(struct daemon *d, long dur_ms)
{
	char why[96];
	int fd, n;

	if (d->c.observe) {
		say("observe: would request the return to Android (%s)", d->c.return_file);
		return;
	}
	fd = open(d->c.return_file, O_WRONLY | O_CREAT | O_EXCL, 0644);
	if (fd < 0 && errno != EEXIST) {
		say("return request %s: %s", d->c.return_file, strerror(errno));
		return;
	}
	if (fd >= 0) {
		n = snprintf(why, sizeof(why), "power key held %ld ms (the return hold)\n", dur_ms);
		if (n > 0 && n < (int)sizeof(why) && write(fd, why, n) != n) {
			/* the file's existence is the request */
		}
		close(fd);
	}
	say("return to Android requested (%s); the init takes it from here", d->c.return_file);
	snprintf(d->last, sizeof(d->last), "return requested");
	write_state(d);
}

static void cue_set(struct daemon *d, int on)
{
	if (d->c.observe || !d->c.cue_file)
		return;
	if (on) {
		char tmp[520];
		FILE *f;
		snprintf(tmp, sizeof(tmp), "%s.new", d->c.cue_file);
		f = fopen(tmp, "w");
		if (!f)
			return;
		fputs("return\n", f);
		if (fclose(f) == 0)
			rename(tmp, d->c.cue_file);
	} else {
		unlink(d->c.cue_file);
	}
}

/* While the key is held: the cue from --return-min-ms to --return-max-ms after the press was read. */
static void cue_tick(struct daemon *d)
{
	double held;

	if (d->c.return_min_ms <= 0 || d->press_us < 0)
		return;
	held = (mono_s() - d->press_mono) * 1000.0;
	if (d->cue == 0 && held >= d->c.return_min_ms && held <= d->c.return_max_ms) {
		d->cue = 1;
		say("held %.0f ms: release now to return to Android (until %ld ms)%s", held, d->c.return_max_ms,
		    d->c.observe ? " (observe: no cue file)" : "");
		cue_set(d, 1);
		/* The in-headset sign: only awake, nothing running, the display not blanked by a sleep. */
		if (d->st == ST_AWAKE && !d->wake_failed && !d->hook_pid && !d->pending_restore &&
		    !d->pending_resume && !marked_asleep(d))
			start_hook(d, "cue");
	} else if (d->cue == 1 && held > d->c.return_max_ms) {
		d->cue = 2;
		say("held %.0f ms: past the return window; releasing now does nothing", held);
		cue_set(d, 0);
	}
}

static void do_sleep(struct daemon *d)
{
	if (d->c.observe) {
		start_hook(d, "sleep");
		set_state(d, ST_ASLEEP, "observe sleep");
	} else if (start_hook(d, "sleep") == 0) {
		set_state(d, ST_SLEEPING, "sleep started");
	} else {
		set_state(d, ST_AWAKE, "sleep hook did not start");
	}
}

/* The sleep request of the menus (state_dir/request holding "sleep"): taken as a short press while awake, never a
 * wake (the menus are not shown while asleep). The file is removed whatever it held. */
static void check_request(struct daemon *d)
{
	char p[512], w[16] = "";
	FILE *f;

	snprintf(p, sizeof(p), "%s/request", d->c.state_dir);
	f = fopen(p, "re");
	if (!f)
		return;
	if (!fgets(w, sizeof(w), f))
		w[0] = 0;
	fclose(f);
	unlink(p);
	w[strcspn(w, "\n")] = 0;
	if (strcmp(w, "sleep")) {
		say("request '%.15s': not a request this daemon takes; removed", w);
		return;
	}
	if (d->hook_pid || d->pending_restore || d->pending_resume) {
		say("sleep request: a hook is running (%s): ignored", d->hook_arg ? d->hook_arg : "wake");
		return;
	}
	if (d->st == ST_ASLEEP && d->marked && !marked_asleep(d)) {
		say("the hook's mark is gone (resumed by its guard): awake");
		set_state(d, ST_AWAKE, "resumed by the guard");
	}
	if (d->st != ST_AWAKE || d->wake_failed) {
		say("sleep request: not awake (%s): ignored", state_name[d->st]);
		return;
	}
	say("sleep request (menu): sleep");
	do_sleep(d);
}

static void on_release(struct daemon *d, int64_t t_us)
{
	long dur_ms;
	enum press p;

	if (d->press_us < 0) {
		say("release without a press: ignored");
		return;
	}
	dur_ms = (long)((t_us - d->press_us) / 1000);
	d->press_us = -1;
	if (d->cue == 1)
		cue_set(d, 0);
	d->cue = 0;
	d->presses++;
	if (dur_ms < 0) {
		say("press with a negative length (%ld ms): ignored", dur_ms);
		return;
	}
	p = classify(&d->c, dur_ms);
	if (p == PRESS_LONG) {
		say("press %ld ms: long press, nothing done (the PMIC's own long-press reset is the hardware's)",
		    dur_ms);
		snprintf(d->last, sizeof(d->last), "long press %ld ms ignored", dur_ms);
		write_state(d);
		return;
	}
	if (t_us - d->last_action_us < (int64_t)d->c.gap_ms * 1000) {
		say("press %ld ms: within %ld ms of the last action: ignored", dur_ms, d->c.gap_ms);
		return;
	}
	if (p == PRESS_RETURN) {
		d->last_action_us = t_us;
		request_return(d, dur_ms);
		return;
	}
	if (d->hook_pid || d->pending_restore) {
		say("press %ld ms: a hook is running (%s): ignored", dur_ms, d->hook_arg ? d->hook_arg : "wake");
		return;
	}
	d->last_action_us = t_us;
	if (d->st == ST_ASLEEP && d->marked && !marked_asleep(d)) {
		say("the hook's mark is gone (resumed by its guard): awake");
		set_state(d, ST_AWAKE, "resumed by the guard");
	}
	if (d->st == ST_AWAKE && !d->wake_failed) {
		say("press %ld ms: short press: sleep", dur_ms);
		do_sleep(d);
	} else {
		say("press %ld ms: short press: wake", dur_ms);
		if (d->c.observe) {
			start_hook(d, "wake");
			set_state(d, ST_AWAKE, "observe wake");
		} else if (start_hook(d, "wake") == 0) {
			set_state(d, ST_WAKING, "wake started");
		} else {
			d->wake_failed = 1;
			set_state(d, ST_AWAKE, "wake hook did not start");
		}
	}
}

static void on_event(struct daemon *d, const struct input_event *ev)
{
	int64_t t_us = (int64_t)ev->input_event_sec * 1000000 + ev->input_event_usec;

	if (ev->type != EV_KEY)
		return;
	if (ev->code != KEY_POWER) {
		if (ev->value == 1)
			say("key %u pressed: not the power key, nothing done", ev->code);
		return;
	}
	if (ev->value == 1) {
		d->press_us = t_us;
		d->press_mono = mono_s();
		d->cue = 0;
	} else if (ev->value == 0) {
		on_release(d, t_us);
	}
	/* value 2 = autorepeat: ignored */
}

/* /dev/input/eventN of the device named NAME in the devices list; 0 or -1. */
static int find_dev(const struct cfg *c, char *out, size_t n)
{
	FILE *f = fopen(c->devices, "r");
	char line[512];
	int match = 0;

	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f)) {
		if (!strncmp(line, "N: Name=\"", 9)) {
			char *e = strchr(line + 9, '"');
			match = e && (size_t)(e - (line + 9)) == strlen(c->name) &&
				!strncmp(line + 9, c->name, strlen(c->name));
		} else if (match && !strncmp(line, "H: Handlers=", 12)) {
			char *p = strstr(line, "event");
			while (p && (p != line + 12 && p[-1] != ' ' && p[-1] != '='))
				p = strstr(p + 1, "event");
			if (p) {
				int k = 0;
				while (p[5 + k] >= '0' && p[5 + k] <= '9')
					k++;
				if (k > 0 && k < 6) {
					snprintf(out, n, "%s/%.*s", c->devdir, 5 + k, p);
					fclose(f);
					return 0;
				}
			}
			match = 0;
		}
	}
	fclose(f);
	return -1;
}

static int open_dev(struct daemon *d)
{
	char path[256];
	const char *p = d->c.dev;
	int fd;

	if (!p) {
		if (find_dev(&d->c, path, sizeof(path)) != 0)
			return -1;
		p = path;
	}
	fd = open(p, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd >= 0)
		say("reading %s (%s)", p, d->c.dev ? "given" : d->c.name);
	return fd;
}

static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

/* Run the wake hook to its end (bounded), for the exit path. */
static void wake_before_exit(struct daemon *d)
{
	double t0 = mono_s();

	if (d->hook_pid) {
		while (d->hook_pid && mono_s() - t0 < d->c.hook_max_s + 6) {
			reap(d);
			usleep(100000);
		}
	}
	if (d->st != ST_ASLEEP && d->st != ST_SLEEPING && !d->pending_restore && !d->pending_resume)
		return;
	if (d->c.observe)
		return;
	say("exiting while asleep: running resume first");
	d->pending_restore = 0;
	d->pending_resume = 0;
	if (start_hook(d, "resume") != 0)
		return;
	t0 = mono_s();
	while (d->hook_pid && mono_s() - t0 < d->c.hook_max_s + 6) {
		reap(d);
		usleep(100000);
	}
}

static long num_arg(const char *s, long lo, long hi, const char *what)
{
	char *e;
	long v = strtol(s, &e, 10);

	if (!*s || *e || v < lo || v > hi) {
		fprintf(stderr, "oqvr-sleepd: %s must be %ld..%ld (got '%s')\n", what, lo, hi, s);
		exit(2);
	}
	return v;
}

static int selftest(void)
{
	struct cfg c = { .short_max_ms = 800, .return_min_ms = 0, .return_max_ms = 6000 };
	struct cfg r = { .short_max_ms = 800, .return_min_ms = RETURN_MIN_DEFAULT, .return_max_ms = RETURN_MAX_DEFAULT };
	int bad = 0;

#define T(cond) do { if (!(cond)) { fprintf(stderr, "selftest: FAIL %s\n", #cond); bad++; } } while (0)
	T(classify(&c, 0) == PRESS_SHORT);
	T(classify(&c, 799) == PRESS_SHORT);
	T(classify(&c, 800) == PRESS_LONG);
	T(classify(&c, 3000) == PRESS_LONG);
	c.return_min_ms = 3000;
	T(classify(&c, 2999) == PRESS_LONG);
	T(classify(&c, 3000) == PRESS_RETURN);
	T(classify(&c, 6000) == PRESS_RETURN);
	T(classify(&c, 6001) == PRESS_LONG);
	T(classify(&r, 2999) == PRESS_LONG);
	T(classify(&r, 3000) == PRESS_RETURN);
	T(classify(&r, 6000) == PRESS_RETURN);
	T(classify(&r, 6001) == PRESS_LONG);
	T(classify(&r, 10000) == PRESS_LONG);
	T(classify(&r, 12300) == PRESS_LONG);
	T(RETURN_MIN_DEFAULT == 3000 && RETURN_MAX_DEFAULT == 6000);
	T(RETURN_MAX_DEFAULT <= RETURN_MAX_LIMIT && RETURN_MAX_LIMIT <= 6000);
	T(sizeof(struct input_event) == 24);
#undef T
	printf("oqvr-sleepd selftest: %s\n", bad ? "FAIL" : "PASS");
	return bad ? 1 : 0;
}

/* --vt: one TIOCLINUX subcode on the console device; for state, the result is the subcode byte (0 = unblanked). */
static int vt_cmd(const char *what, const char *dev)
{
	char c;
	int fd, rc;

	if (!strcmp(what, "blank"))
		c = TIOCL_BLANKSCREEN;
	else if (!strcmp(what, "unblank"))
		c = TIOCL_UNBLANKSCREEN;
	else if (!strcmp(what, "state"))
		c = TIOCL_BLANKEDSCREEN;
	else {
		fprintf(stderr, "oqvr-sleepd: --vt blank|unblank|state\n");
		return 2;
	}
	fd = open(dev, O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "oqvr-sleepd: --vt %s: open %s: %s\n", what, dev, strerror(errno));
		return 1;
	}
	rc = ioctl(fd, TIOCLINUX, &c);
	if (rc < 0)
		fprintf(stderr, "oqvr-sleepd: --vt %s: TIOCLINUX on %s: %s\n", what, dev, strerror(errno));
	close(fd);
	if (rc < 0)
		return 1;
	if (!strcmp(what, "state"))
		printf("%s\n", rc ? "blanked" : "unblanked");
	else
		printf("vt %s: done\n", what);
	return 0;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: oqvr-sleepd [--observe] [--hook PATH] [--dev PATH | --name NAME] [--state-dir DIR]\n"
		"                [--short-max-ms N] [--return-min-ms N --return-max-ms N | --no-return]\n"
		"                [--return-file PATH] [--cue-file PATH]\n"
		"                [--gap-ms N] [--hook-max-s N] [--seconds N] [--exit-on-eof]\n"
		"                [--devices FILE] [--dev-dir DIR]\n"
		"       oqvr-sleepd --vt blank|unblank|state [--vt-dev PATH]\n"
		"       oqvr-sleepd --selftest\n");
	exit(2);
}

int main(int argc, char **argv)
{
	struct daemon d;
	struct sigaction sa;
	double t_start, next_open = 0;
	int fd = -1, i;

	memset(&d, 0, sizeof(d));
	d.c = (struct cfg){ .name = NAME_DEFAULT, .devices = DEVICES_DEFAULT, .devdir = DEVDIR_DEFAULT,
			    .state_dir = STATE_DEFAULT, .return_file = RETURN_DEFAULT, .cue_file = CUE_DEFAULT,
			    .short_max_ms = 800, .return_min_ms = RETURN_MIN_DEFAULT,
			    .return_max_ms = RETURN_MAX_DEFAULT, .gap_ms = 1500, .hook_max_s = 30 };
	if (argc >= 3 && !strcmp(argv[1], "--vt")) {
		if (argc == 3)
			return vt_cmd(argv[2], "/dev/tty0");
		if (argc == 5 && !strcmp(argv[3], "--vt-dev"))
			return vt_cmd(argv[2], argv[4]);
		usage();
	}
	for (i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(a, "--selftest"))
			return selftest();
		if (!strcmp(a, "--observe")) { d.c.observe = 1; continue; }
		if (!strcmp(a, "--exit-on-eof")) { d.c.exit_on_eof = 1; continue; }
		if (!strcmp(a, "--no-return")) { d.c.return_min_ms = 0; continue; }
		if (!v)
			usage();
		i++;
		if (!strcmp(a, "--hook")) d.c.hook = v;
		else if (!strcmp(a, "--dev")) d.c.dev = v;
		else if (!strcmp(a, "--name")) d.c.name = v;
		else if (!strcmp(a, "--devices")) d.c.devices = v;
		else if (!strcmp(a, "--dev-dir")) d.c.devdir = v;
		else if (!strcmp(a, "--state-dir")) d.c.state_dir = v;
		else if (!strcmp(a, "--return-file")) d.c.return_file = v;
		else if (!strcmp(a, "--cue-file")) d.c.cue_file = v;
		else if (!strcmp(a, "--short-max-ms")) d.c.short_max_ms = num_arg(v, 100, 2000, a);
		/* No window reaches past RETURN_MAX_LIMIT (6 s): half the PMIC's power-key hard reset bound. */
		else if (!strcmp(a, "--return-min-ms")) d.c.return_min_ms = num_arg(v, 0, RETURN_MAX_LIMIT - 1000, a);
		else if (!strcmp(a, "--return-max-ms")) d.c.return_max_ms = num_arg(v, 1000, RETURN_MAX_LIMIT, a);
		else if (!strcmp(a, "--gap-ms")) d.c.gap_ms = num_arg(v, 0, 10000, a);
		else if (!strcmp(a, "--hook-max-s")) d.c.hook_max_s = num_arg(v, 1, 300, a);
		else if (!strcmp(a, "--seconds")) d.c.seconds = num_arg(v, 0, 86400, a);
		else
			usage();
	}
	if (!d.c.observe && !d.c.hook) {
		fprintf(stderr, "oqvr-sleepd: --hook PATH is needed unless --observe\n");
		return 2;
	}
	if (d.c.return_min_ms > 0 && (d.c.return_min_ms < d.c.short_max_ms + 1000 ||
				      d.c.return_max_ms <= d.c.return_min_ms)) {
		fprintf(stderr, "oqvr-sleepd: the return window must start >= 1000 ms after --short-max-ms and end after it starts\n");
		return 2;
	}
	mkdir(d.c.state_dir, 0755);
	d.press_us = -1;
	d.last_action_us = INT64_MIN / 2;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	say("start: %s, short < %ld ms, return press %s %ld-%ld ms, gap %ld ms, hook %s (max %ld s)",
	    d.c.observe ? "observe (no hook, no return request)" : "active", d.c.short_max_ms,
	    d.c.return_min_ms > 0 ? "on" : "off", d.c.return_min_ms, d.c.return_max_ms, d.c.gap_ms,
	    d.c.hook ? d.c.hook : "-", d.c.hook_max_s);
	cue_set(&d, 0);
	set_state(&d, ST_AWAKE, "start");
	t_start = mono_s();

	while (!g_stop) {
		struct pollfd pfd;
		int r;

		if (d.c.seconds && mono_s() - t_start >= d.c.seconds) {
			say("--seconds %ld reached", d.c.seconds);
			break;
		}
		reap(&d);
		cue_tick(&d);
		check_request(&d);
		if (fd < 0) {
			if (mono_s() >= next_open) {
				fd = open_dev(&d);
				if (fd < 0) {
					say("no %s input device yet: retrying every 2 s", d.c.dev ? d.c.dev : d.c.name);
					next_open = mono_s() + 2.0;
				}
			}
			if (fd < 0) {
				usleep(200000);
				continue;
			}
		}
		pfd.fd = fd;
		pfd.events = POLLIN;
		r = poll(&pfd, 1, 200);
		if (r < 0 && errno == EINTR)
			continue;
		if (r > 0) {
			struct input_event ev[16];
			ssize_t n = read(fd, ev, sizeof(ev));
			if (n > 0) {
				size_t k;
				if (n % sizeof(ev[0]))
					say("short read %zd bytes: the tail is dropped", n);
				for (k = 0; k < (size_t)n / sizeof(ev[0]); k++)
					on_event(&d, &ev[k]);
			} else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
				if (d.c.exit_on_eof) {
					say("end of input");
					break;
				}
				say("input device gone (%s): reopening", n == 0 ? "EOF" : strerror(errno));
				close(fd);
				fd = -1;
				next_open = mono_s() + 2.0;
			}
		}
	}
	if (fd >= 0)
		close(fd);
	if (d.cue == 1)
		cue_set(&d, 0);
	if (g_stop)
		say("signal: stopping");
	wake_before_exit(&d);
	/* --exit-on-eof (tests): let a running hook finish within its bound. */
	{
		double t0 = mono_s();
		while (d.hook_pid && mono_s() - t0 < d.c.hook_max_s + 6) {
			reap(&d);
			usleep(50000);
		}
	}
	say("exit: state %s%s", state_name[d.st], d.wake_failed ? " (wake failed)" : "");
	return 0;
}
