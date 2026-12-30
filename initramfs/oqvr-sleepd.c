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
 *   volume keys, key repeat                        -> nothing done (the volume keys are oqvr-menud's)
 *   the file --state-dir/request holding "sleep"  -> as a short press while awake (the menus' Sleep, written by
 *                                                     oqvr-menud); ignored otherwise; the file is removed either way
 *
 * With --auto-file FILE (the user's setting: "off", or "on [LIGHT_S [END_S]]", by default on 30 300, looked at
 * again every second; no file is the default) the headset also sleeps by itself when it is taken off, never deeper
 * than the light sleep:
 *
 *   off the head for LIGHT_S     -> HOOK light: the light sleep. The proximity sensor goes on, and putting the headset
 *                                   on runs HOOK wake. While the games launcher's programs run: HOOK pause, the light
 *                                   sleep that leaves the runtime and those programs there and freezes the game. While
 *                                   SteamVR or an installed program runs (a unit with a process in it), which can't
 *                                   be paused: nothing yet
 *   off the head for END_S       -> HOOK light, which ends what still runs; with a hold (below) HOOK pause instead, and
 *                                   HOOK light once the last hold is over
 *   a short press                -> awake: HOOK sleep. In the light sleep: HOOK deepen (out of a pause HOOK sleep). The
 *                                   sensor goes off and only the power key wakes, so a covered sensor (in a bag) does
 *                                   not; the menus' Sleep too. Only this sleep may become the deep one, which is the
 *                                   monitor's. A headset that is on the head, or whose sensor says nothing, is woken by
 *                                   a press in the light sleep instead
 *
 * The reading is the runtime's (--worn-file, one line "on|off|unknown SINCE_MS BEAT_MS" on the monotonic clock). A
 * reading that is missing, unknown or older than WORN_STALE_MS counts as worn: it never starts a sleep, and the
 * time off the head starts again after it. auto_step() is all of these decisions. The state file says what began the last
 * sleep (cause=key, menu or off-head).
 *
 * --awake-file FILE: while it exists a headset off the head stays awake, and the time off the head starts after it (the
 * menu's "Connect to PC": the PC is being used, and the headset lies beside it). The power key sleeps as ever.
 *
 * Holds: work that the END_S step must not end (a download) has a file --state-dir/holds/NAME, "UNTIL_MS TAKEN_MS
 * REASON" on the monotonic clock. It counts until that time, and on battery only from HOLD_MIN_CAP % up. A hold keeps
 * nothing awake: not the light sleep's dark display, not a short press (which removes them all), not the monitor's stops.
 *
 *   oqvr-sleepd --hold take NAME SECONDS REASON...   take or renew it (NAME: a-z, 0-9 and -)
 *   oqvr-sleepd --hold release NAME | list | active  active: exit 0 while one counts, else 1
 *
 * The daemon itself never writes to a device: it opens the input device read-only, writes only its own
 * state file under --state-dir, the cue file and (if enabled) the return request file, and runs the hook. Everything
 * a sleep or wake does lives in the hook. --observe runs no hook and creates no file except the state
 * file: it only logs what it would do. The hook gets OQVR_SLEEP_DAEMON_PID (this daemon, which the hook's guard watches
 * while asleep) and OQVR_SLEEP_DIR (--state-dir) in its environment.
 *
 * Rules:
 *   - durations come from the kernel's event timestamps on the monotonic clock (evdev's default is the wall clock,
 *     which the first time sync steps by months); a device that refuses that clock: the time each event was read;
 *   - one hook at a time; a press while a hook runs is logged and dropped;
 *   - presses closer than --gap-ms to the last action are dropped (key bounce, double presses);
 *   - a hook that runs longer than --hook-max-s gets SIGTERM (its process group), then SIGKILL 5 s later,
 *     and counts as failed;
 *   - a failed sleep runs the wake hook at once (put back what the sleep changed);
 *   - a failed cue runs HOOK resume at once (the display lit again);
 *   - a failed wake leaves the state "awake (wake failed)": the next short press runs wake again;
 *   - a short press that began within --gap-ms of a wake by putting the headset on is dropped: it was meant to wake;
 *   - asleep, the mark --state-dir/asleep that the sleep hook left gone (its guard resumed on the init's
 *     request): the daemon counts as awake again, so the next short press sleeps and the time off the head starts anew;
 *   - a sleep by itself that failed twice in a row is tried again only after RETRY_S;
 *   - on SIGTERM/SIGINT while asleep, HOOK resume runs (bounded) before the daemon exits, so the headset is
 *     never left asleep without its switch; if the daemon dies otherwise, the hook's guard resumes.
 *
 * oqvr-sleepd --vt blank|unblank|state [--vt-dev PATH] (a one-shot helper for the hook, not the daemon): the text
 * console's blank through TIOCLINUX on /dev/tty0. blank (TIOCL_BLANKSCREEN) is the console's DPMS off: the DRM
 * console powers the panel and the display pipeline down; unblank (TIOCL_UNBLANKSCREEN) powers them up again;
 * state (TIOCL_BLANKEDSCREEN) only reads and prints "blanked" or "unblanked". Exit 0 done, 1 the ioctl failed.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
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
#define WORN_DEFAULT "/tmp/oqvr/worn"
#define CGROUP_DEFAULT "/sys/fs/cgroup/system.slice"
/* The installed packages' programs, from there */
#define APPS_UNITS "../oqvr.slice/oqvr-apps.slice/oqvr-app-*"
#define LIGHT_S_DEFAULT 30
#define END_S_DEFAULT 300
/* The light sleep's sensor says nothing for this long: said, and a press wakes */
#define BLIND_S 10
#define RETRY_S 300
/* Holds on battery end here, well above the monitor's own limits (15 % its warning, 10 % the return) */
#define HOLD_MIN_CAP 20
#define HOLD_MAX_S 86400
#define PS_CAP "/sys/class/power_supply/bq27z561-0/capacity"
#define PS_INPUT "/sys/bus/spmi/drivers/quest2-charger-status/*/charger_keepalive"
/* The runtime writes its line again every 2 s: two of them missed and it says nothing any more. */
#define WORN_STALE_MS 5000
/* Covered for this long = put on: a hand passing the sensor does not light the display. */
#define PUT_ON_MS 300
/*
 * The power key held alone ends in the PMIC's hard reset (KPDPWR S2, enabled) at about 12.3 s at the latest
 * (S1 10.256 s + S2 2 s), possibly sooner with the PMIC's power-on timers. The return window ends at 6 s, half
 * of that bound: no accepted window may reach past RETURN_MAX_LIMIT, so nobody is asked to hold the key longer.
 */
#define RETURN_MIN_DEFAULT 3000
#define RETURN_MAX_DEFAULT 6000
/* The hook's own bounds, one after the other, have to end first (oqvr-sleep: in a wake the display's retry, the
 * client's resume 20 s, its stop 15 s and first frame 8 s, a lock 20 s; in a sleep the units 12 s as well). */
#define HOOK_MAX_DEFAULT 90
/* On the daemon's own exit a hook gets no longer than this, so the service's stop stays short. */
#define EXIT_WAIT_MAX 36
#define RETURN_MAX_LIMIT 6000

enum press { PRESS_SHORT, PRESS_RETURN, PRESS_LONG };
enum state { ST_AWAKE, ST_SLEEPING, ST_ASLEEP, ST_WAKING };
enum worn { WORN_UNKNOWN, WORN_ON, WORN_OFF };
enum act { ACT_NONE, ACT_LIGHT, ACT_PAUSE, ACT_WAKE };
/* What runs in units of its own: nothing the light sleep would end, what HOOK pause can leave there, or what it can't
 * pause */
enum runs { RUNS_NONE, RUNS_GAMES, RUNS_OTHER };
/* The sleep it is in; only LIGHT and PAUSED end by putting the headset on */
enum kind { KEYED, LIGHT, PAUSED };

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
	const char *auto_file;  /* NULL: no sleep by itself */
	const char *worn_file;
	const char *awake_file; /* NULL: none */
	const char *cgroup_dir;
};

/* What a look at the headset gives auto_step(). Times in ms, monotonic. */
struct look {
	int on;                 /* the setting */
	int64_t light_ms, end_ms;
	enum runs runs;         /* what a light sleep would end */
	int held;               /* a hold counts */
	enum worn worn;
	int64_t since;          /* when worn became what it is */
};

/* What it keeps between two of them. */
struct autos {
	int asleep;             /* the state as last seen */
	int64_t entered;        /* when that state was first seen */
	int64_t lost;           /* awake: when the reading was last lost */
};

struct daemon {
	struct cfg c;
	enum state st;
	int wake_failed;
	int read_time;          /* the input device keeps the wall clock: its event times are not used */
	int64_t press_us;       /* time of the last press (monotonic), -1 if none pending */
	double press_mono;      /* monotonic s when that press was read */
	int cue;                /* 0 none, 1 shown, 2 window passed while held */
	int64_t last_action_us; /* time (monotonic) of the last action taken, INT64_MIN/2 if none */
	unsigned presses;
	pid_t hook_pid;
	const char *hook_arg;
	double hook_start;      /* monotonic s */
	int hook_termed;
	double hook_term_at;
	int pending_restore;    /* a failed sleep: run wake next */
	int pending_resume;     /* a failed cue: run resume next */
	int marked;             /* the sleep hook made its mark state_dir/asleep */
	struct autos a;
	const char *cause;      /* what began the last sleep: key, menu, off-head; NULL: none yet */
	int64_t off_from;       /* off-head: since when it was off */
	enum kind kind;         /* the last sleep's */
	int auto_wake;          /* the wake hook runs because the headset was put on */
	double woke;            /* monotonic s: when the last such wake ended */
	double blind_since;     /* monotonic s: the light sleep without a reading since then; 0: it has one */
	int blind;              /* for BLIND_S or longer */
	int failed;             /* sleeps by itself that failed, in a row */
	double not_before;      /* monotonic s: no sleep by itself before */
	double next_look;       /* monotonic s */
	char auto_said[64];     /* the setting as last logged */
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

/*
 * The sleep by itself: what to do at time now (ms). kind = the sleep it is in, off_from = when a headset in the light
 * sleep came off the head; k is this function's own memory. Pure: no clock, no file.
 */
static enum act auto_step(struct autos *k, const struct look *l, int asleep, enum kind kind, int64_t off_from, int64_t now)
{
	int64_t from;

	if (asleep != k->asleep || !k->entered) {
		k->asleep = asleep;
		k->entered = now;
	}
	if (!asleep && l->worn == WORN_UNKNOWN)
		k->lost = now;
	if (!l->on)
		return ACT_NONE;
	if (!asleep) {
		if (l->worn != WORN_OFF)
			return ACT_NONE;
		/* A wake by the key with nobody wearing it, or a lost reading: the whole time again */
		from = l->since > k->entered ? l->since : k->entered;
		if (k->lost > from)
			from = k->lost;
		if (now - from >= l->end_ms)
			return l->held && l->runs != RUNS_NONE ? ACT_PAUSE : ACT_LIGHT;
		if (now - from < l->light_ms || l->runs == RUNS_OTHER)
			return ACT_NONE;
		return l->runs == RUNS_GAMES ? ACT_PAUSE : ACT_LIGHT;
	}
	/* Nothing here ends a sleep by the key */
	if (kind == KEYED)
		return ACT_NONE;
	if (l->worn == WORN_ON)
		return now - l->since >= PUT_ON_MS ? ACT_WAKE : ACT_NONE;
	return kind == PAUSED && !l->held && now - off_from >= l->end_ms ? ACT_LIGHT : ACT_NONE;
}

/* The runtime's line, at time now (ms). Pure. */
static enum worn worn_parse(const char *line, int64_t now, int64_t *since)
{
	char w[16];
	long long s, b;

	*since = now;
	if (sscanf(line, "%15s %lld %lld", w, &s, &b) != 3 || b > now || now - b > WORN_STALE_MS || s > b)
		return WORN_UNKNOWN;
	*since = s;
	return !strcmp(w, "on") ? WORN_ON : !strcmp(w, "off") ? WORN_OFF : WORN_UNKNOWN;
}

/* The setting's line. 0 = understood; else the defaults, on. Pure. */
static int auto_parse(const char *line, struct look *l)
{
	char w[16] = "", rest[2];
	long a = LIGHT_S_DEFAULT, b = END_S_DEFAULT;
	int n = sscanf(line, "%15s %ld %ld %1s", w, &a, &b, rest);
	/* a word that is no number ends the scan early */
	int words = 0, in = 0;
	const char *p;

	for (p = line; *p; p++) {
		int c = *p != ' ' && *p != '\t' && *p != '\n';
		words += c && !in;
		in = c;
	}
	l->on = strncmp(w, "off", 3) != 0;      /* whatever follows: never a sleep against that word */
	if (n == 2 && b < a)
		b = a;
	if (words && l->on && (n != words || n > 3 || strcmp(w, "on") || a < 1 || b < a || b > 86400)) {
		l->on = 1;
		l->light_ms = LIGHT_S_DEFAULT * 1000;
		l->end_ms = END_S_DEFAULT * 1000;
		return -1;
	}
	l->light_ms = (int64_t)a * 1000;
	l->end_ms = (int64_t)b * 1000;
	return 0;
}

/* What the state file says after the state. */
static const char *state_note(const struct daemon *d)
{
	if (d->wake_failed)
		return " (wake failed)";
	if (d->st != ST_ASLEEP || d->kind == KEYED)
		return "";
	if (d->blind)
		return " (light, no sensor: the key wakes)";
	return d->kind == PAUSED ? " (light, programs kept)" : " (light)";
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
	fprintf(f, "state=%s%s mode=%s presses=%u cause=%s last=%s\n", state_name[d->st], state_note(d),
		d->c.observe ? "observe" : "active", d->presses, d->cause ? d->cause : "none",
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
	if (!strcmp(arg, "deepen")) {
		/* Whatever it gave: the sleep stands, and the key wakes it */
		d->kind = KEYED;
		set_state(d, ST_ASLEEP, rc ? "deepen failed" : "deepen ok");
	} else if (!strcmp(arg, "sleep") || !strcmp(arg, "light") || !strcmp(arg, "pause")) {
		if (rc == 0) {
			d->failed = 0;
			set_state(d, ST_ASLEEP, "sleep ok");
		} else {
			say("sleep failed: running wake to put back what it changed");
			if (d->kind != KEYED && ++d->failed >= 2) {
				say("failed %d times in a row: not by itself again for %d s", d->failed, RETRY_S);
				d->not_before = mono_s() + RETRY_S;
			}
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
			d->a.entered = 0;       /* the time off the head starts here, after a failed sleep too */
			if (d->auto_wake)
				d->woke = mono_s();
			set_state(d, ST_AWAKE, d->pending_restore ? "restored after a failed sleep" :
				  !strcmp(arg, "resume") ? "resume ok" : "wake ok");
		} else {
			d->wake_failed = 1;
			say("wake failed: the state stays as the hook left it; the safety monitor and the way back "
			    "to Android do not depend on this program; a short press runs wake again");
			set_state(d, ST_AWAKE, "wake failed");
		}
		d->auto_wake = 0;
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
	/* Seen while the hook runs: its guard may resume, and remove the mark, before the hook's end is seen here */
	if (d->st == ST_SLEEPING && marked_asleep(d))
		d->marked = 1;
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

/* The sleep hook's mark gone while asleep: its guard resumed for the init. Awake then, and the time off the head
 * starts here. */
static void guard_resumed(struct daemon *d)
{
	if (d->st != ST_ASLEEP || !d->marked || marked_asleep(d))
		return;
	say("the hook's mark is gone (resumed by its guard): awake");
	d->a.entered = 0;
	set_state(d, ST_AWAKE, "resumed by the guard");
}

/* The request file's one line: who asked and why, which the init puts into the return's reason (pmsg), for the app.
 * The return starts on the file's existence, so the line is written under another name first and linked into place
 * (never over an earlier request); if that fails, the file alone is still the request. */
static void request_return(struct daemon *d, long dur_ms)
{
	char why[96], tmp[512];
	int fd, n, done = 0;

	if (d->c.observe) {
		say("observe: would request the return to Android (%s)", d->c.return_file);
		return;
	}
	snprintf(tmp, sizeof(tmp), "%s.%ld", d->c.return_file, (long)getpid());
	unlink(tmp);
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0644);
	if (fd >= 0) {
		n = snprintf(why, sizeof(why), "power key held %ld ms (the return hold)\n", dur_ms);
		done = write(fd, why, n) == n;
		close(fd);
		done = done && (link(tmp, d->c.return_file) == 0 || errno == EEXIST);
		unlink(tmp);
	}
	if (!done) {
		fd = open(d->c.return_file, O_WRONLY | O_CREAT, 0644);
		if (fd < 0) {
			say("return request %s: %s", d->c.return_file, strerror(errno));
			return;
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

/* The first line of a file, "" if there is none. */
static void first_line(const char *path, char *out, size_t n)
{
	FILE *f = fopen(path, "re");

	out[0] = 0;
	if (!f)
		return;
	if (!fgets(out, (int)n, f))
		out[0] = 0;
	fclose(f);
}

/* 1 if the unit (or a pattern of them) has a process in it. */
static int unit_up(const struct daemon *d, const char *unit)
{
	char p[512], l[64];
	glob_t g;
	size_t k;
	int up = 0;

	snprintf(p, sizeof(p), "%s/%s.service/cgroup.events", d->c.cgroup_dir, unit);
	if (glob(p, 0, NULL, &g))
		return 0;
	for (k = 0; k < g.gl_pathc && !up; k++) {
		FILE *f = fopen(g.gl_pathv[k], "re");

		while (f && fgets(l, sizeof(l), f))
			up |= !strcmp(l, "populated 1\n");
		if (f)
			fclose(f);
	}
	globfree(&g);
	return up;
}

/* ---- holds ---- */

struct hold {
	int64_t until, taken;
	char reason[96];
};

static int hold_name_ok(const char *n)
{
	size_t k = strspn(n, "abcdefghijklmnopqrstuvwxyz0123456789-");

	return k > 0 && k <= 32 && !n[k];
}

/* 0 = read; its time is the caller's to judge. */
static int hold_read(const char *dir, const char *name, struct hold *h)
{
	char p[512], l[160];
	long long u, t;
	int at = 0;

	snprintf(p, sizeof(p), "%s/holds/%s", dir, name);
	first_line(p, l, sizeof(l));
	if (sscanf(l, "%lld %lld %n", &u, &t, &at) != 2)
		return -1;
	h->until = u;
	h->taken = t;
	snprintf(h->reason, sizeof(h->reason), "%.*s", (int)strcspn(l + at, "\n"), l + at);
	return 0;
}

/* A path of the system, under OQVR_SLEEP_SYSROOT in tests (the hook's own switch). */
static const char *sys_path(const char *p, char *out, size_t n)
{
	const char *root = getenv("OQVR_SLEEP_SYSROOT");

	snprintf(out, n, "%s%s", root ? root : "", p);
	return out;
}

/* The pack's charge in % when it is under HOLD_MIN_CAP with no cable in (a cable that can't be read is none); else -1.
 * A gauge that can't be read ends no hold: the monitor acts on that. */
static int hold_battery_low(void)
{
	char p[512], l[96], w[16];
	glob_t g;
	int cap, cable = 0;

	first_line(sys_path(PS_CAP, p, sizeof(p)), l, sizeof(l));
	if (sscanf(l, "%d", &cap) != 1 || cap >= HOLD_MIN_CAP)
		return -1;
	if (!glob(sys_path(PS_INPUT, p, sizeof(p)), 0, NULL, &g)) {
		FILE *f = fopen(g.gl_pathv[0], "re");

		while (f && fgets(l, sizeof(l), f))
			if (sscanf(l, "input %15s", w) == 1)
				cable = !strcmp(w, "yes");
		if (f)
			fclose(f);
		globfree(&g);
	}
	return cable ? -1 : cap;
}

/* The holds that count at time now (ms); print: every one, a line each. One whose time is over is removed. */
static int holds(const char *dir, int64_t now, int print)
{
	char p[512];
	struct dirent *e;
	struct hold h;
	DIR *f;
	int n = 0, low = -1;

	snprintf(p, sizeof(p), "%s/holds", dir);
	f = opendir(p);
	while (f && (e = readdir(f))) {
		if (!hold_name_ok(e->d_name))
			continue;
		if (hold_read(dir, e->d_name, &h) || h.until <= now) {
			snprintf(p, sizeof(p), "%s/holds/%s", dir, e->d_name);
			unlink(p);
			continue;
		}
		if (!n++)
			low = hold_battery_low();
		if (print)
			printf("%s: %s (for %lld s, %lld s left)\n", e->d_name, h.reason,
			       (long long)(now - h.taken) / 1000, (long long)(h.until - now) / 1000);
	}
	if (f)
		closedir(f);
	if (print && low >= 0)
		printf("not counted: the battery is at %d %%, under %d %%, with no cable in\n", low, HOLD_MIN_CAP);
	return low >= 0 ? 0 : n;
}

static int hold_cmd(int argc, char **argv)
{
	const char *dir = getenv("OQVR_SLEEP_DIR"), *what = argc > 0 ? argv[0] : "";
	char p[512], tmp[512], *e;
	int64_t now = (int64_t)(mono_s() * 1000);
	struct hold h;
	FILE *f;
	long s;
	int i, n;

	if (!dir)
		dir = STATE_DEFAULT;
	if (argc == 1 && !strcmp(what, "active"))
		return holds(dir, now, 0) ? 0 : 1;
	if (argc == 1 && !strcmp(what, "list")) {
		n = holds(dir, now, 1);
		printf("OQVR_HOLDS %d\n", n);
		return 0;
	}
	if (argc < 2 || !hold_name_ok(argv[1]))
		goto usage;
	snprintf(p, sizeof(p), "%s/holds/%s", dir, argv[1]);
	if (argc == 2 && !strcmp(what, "release"))
		return unlink(p) && errno != ENOENT ? 1 : 0;
	if (argc < 4 || strcmp(what, "take"))
		goto usage;
	s = strtol(argv[2], &e, 10);
	if (!*argv[2] || *e || s < 1 || s > HOLD_MAX_S)
		goto usage;
	/* A renewed hold keeps the time it was first taken */
	if (hold_read(dir, argv[1], &h) || h.until <= now)
		h.taken = now;
	mkdir(dir, 0755);
	snprintf(tmp, sizeof(tmp), "%s/holds", dir);
	mkdir(tmp, 0755);
	snprintf(tmp, sizeof(tmp), "%s/holds/.%s.%ld", dir, argv[1], (long)getpid());
	f = fopen(tmp, "we");
	if (!f)
		goto failed;
	fprintf(f, "%lld %lld", (long long)now + s * 1000, (long long)h.taken);
	for (i = 3; i < argc; i++) {
		fputc(' ', f);
		for (e = argv[i]; *e; e++)
			fputc(isprint((unsigned char)*e) ? *e : '?', f);
	}
	fputc('\n', f);
	if (fclose(f) == 0 && rename(tmp, p) == 0)
		return 0;
failed:
	fprintf(stderr, "oqvr-sleepd: hold %s: %s\n", argv[1], strerror(errno));
	unlink(tmp);
	return 1;
usage:
	fprintf(stderr, "usage: oqvr-sleepd --hold take NAME SECONDS REASON | release NAME | list | active\n"
		"NAME: 1 to 32 of a-z, 0-9 and -; SECONDS: 1 to %d\n", HOLD_MAX_S);
	return 2;
}

/* The fetch of Steam and Proton needs no runtime, so the light sleep can leave it running, if its hold counts. */
static enum runs what_runs(const struct daemon *d, int held)
{
	if (unit_up(d, "oqvr-steamvr*") || unit_up(d, APPS_UNITS) || (!held && unit_up(d, "oqvr-games-fetch")))
		return RUNS_OTHER;
	return unit_up(d, "oqvr-games-game") || unit_up(d, "oqvr-games-steam") || unit_up(d, "oqvr-games-xwayland") ?
		       RUNS_GAMES : RUNS_NONE;
}

/* Returns the time of the look (ms), which is after the reading was taken. */
static int64_t look(struct daemon *d, struct look *l)
{
	char s[62];
	int64_t now;
	int bad;

	memset(l, 0, sizeof(*l));
	first_line(d->c.auto_file, s, sizeof(s));
	bad = auto_parse(s, l);
	s[strcspn(s, "\n")] = 0;
	if (!d->auto_said[0] || strcmp(s, d->auto_said + 1)) {
		snprintf(d->auto_said, sizeof(d->auto_said), ".%s", s);
		if (l->on)
			say("sleep when taken off: on, after %lld s, what runs ended after %lld s%s%s%s",
			    (long long)l->light_ms / 1000, (long long)l->end_ms / 1000,
			    bad ? " (the setting '" : "", bad ? s : "", bad ? "' is not understood)" : "");
		else
			say("sleep when taken off: off");
	}
	first_line(d->c.worn_file, s, sizeof(s));
	now = (int64_t)(mono_s() * 1000);
	l->worn = worn_parse(s, now, &l->since);
	/* As a reading that is lost: no sleep, and the whole time again */
	if (d->c.awake_file && d->st == ST_AWAKE && l->worn == WORN_OFF && access(d->c.awake_file, F_OK) == 0)
		l->worn = WORN_UNKNOWN;
	/* Only looked at while it can matter */
	if (l->on && ((d->st == ST_AWAKE && l->worn == WORN_OFF) || (d->st == ST_ASLEEP && d->kind == PAUSED))) {
		l->held = holds(d->c.state_dir, now, 0) > 0;
		l->runs = what_runs(d, l->held);
	}
	return now;
}

static void do_sleep(struct daemon *d, enum kind kind, const char *cause)
{
	const char *arg = kind == LIGHT ? "light" : kind == PAUSED ? "pause" : "sleep";

	d->kind = kind;
	d->marked = 0;
	d->cause = cause;
	d->blind = 0;
	d->blind_since = 0;
	if (d->c.observe) {
		start_hook(d, arg);
		set_state(d, ST_ASLEEP, "observe sleep");
	} else if (start_hook(d, arg) == 0) {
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
	guard_resumed(d);
	if (d->st != ST_AWAKE || d->wake_failed) {
		say("sleep request: not awake (%s): ignored", state_name[d->st]);
		return;
	}
	say("sleep request (menu): sleep");
	do_sleep(d, KEYED, "menu");
}

static void do_wake(struct daemon *d)
{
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

/* The light sleep's sensor: one that says nothing for BLIND_S can't wake the headset, which the state file then says. */
static void blind_tick(struct daemon *d, const struct look *l)
{
	int blind;

	if (l->worn != WORN_UNKNOWN)
		d->blind_since = 0;
	else if (!d->blind_since)
		d->blind_since = mono_s();
	blind = d->blind_since && mono_s() - d->blind_since >= BLIND_S;
	if (blind == d->blind)
		return;
	d->blind = blind;
	say(blind ? "the light sleep has no reading of the sensor: only the key wakes" : "the sensor reads again");
	write_state(d);
}

/* The sleep by itself, looked at once a second awake (the times are long) and at every turn asleep. */
static void auto_tick(struct daemon *d)
{
	int64_t now;
	struct look l;
	enum act a;

	if (d->hook_pid || d->pending_restore || d->pending_resume)
		return;
	guard_resumed(d);
	if (!d->c.auto_file || d->wake_failed || d->press_us >= 0 || (d->st == ST_ASLEEP && d->kind == KEYED) ||
	    (d->st == ST_AWAKE && (mono_s() < d->next_look || mono_s() < d->not_before)))
		return;
	/* On the way back to Android */
	if (access(d->c.return_file, F_OK) == 0)
		return;
	d->next_look = mono_s() + 1.0;
	now = look(d, &l);
	if (d->st == ST_ASLEEP)
		blind_tick(d, &l);
	a = auto_step(&d->a, &l, d->st == ST_ASLEEP, d->kind, d->off_from, now);
	switch (a) {
	case ACT_LIGHT:
	case ACT_PAUSE:
		if (d->st == ST_AWAKE)
			d->off_from = l.since > d->a.entered ? l.since : d->a.entered;
		say("off the head for %.0f s: %s", (now - d->off_from) / 1000.0,
		    a == ACT_PAUSE ? (l.held ? "light sleep, a hold keeps what runs" : "light sleep, the game paused") :
		    d->st == ST_ASLEEP ? "light sleep, what was kept ends" : "light sleep");
		do_sleep(d, a == ACT_LIGHT ? LIGHT : PAUSED, "off-head");
		break;
	case ACT_WAKE:
		say("put on: wake");
		d->auto_wake = 1;
		do_wake(d);
		break;
	case ACT_NONE:
		break;
	}
}

/* A short press in the light sleep. */
static void press_in_light(struct daemon *d)
{
	struct look l;

	look(d, &l);
	if (l.worn == WORN_ON || d->blind) {
		say("%s: wake", d->blind ? "the sensor says nothing" : "on the head");
		do_wake(d);
	} else if (d->kind == PAUSED) {
		do_sleep(d, KEYED, "key");
	} else {
		d->cause = "key";
		/* Not started: still the light sleep, and the next press tries again */
		if (start_hook(d, "deepen") != 0 && d->c.observe) {
			d->kind = KEYED;
			set_state(d, ST_ASLEEP, "observe deepen");
		}
	}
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
	if (d->press_mono - d->woke < d->c.gap_ms / 1000.0) {
		say("press %ld ms: the headset was just put on and woke: ignored", dur_ms);
		return;
	}
	d->last_action_us = t_us;
	guard_resumed(d);
	if (d->st == ST_AWAKE && !d->wake_failed) {
		say("press %ld ms: short press: sleep", dur_ms);
		do_sleep(d, KEYED, "key");
	} else if (d->st == ST_ASLEEP && d->kind != KEYED) {
		say("press %ld ms: short press in the light sleep", dur_ms);
		press_in_light(d);
	} else {
		say("press %ld ms: short press: wake", dur_ms);
		do_wake(d);
	}
}

static void on_event(struct daemon *d, const struct input_event *ev)
{
	int64_t t_us = d->read_time ? (int64_t)(mono_s() * 1e6) :
		       (int64_t)ev->input_event_sec * 1000000 + ev->input_event_usec;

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
	int fd, clk = CLOCK_MONOTONIC, ver;

	if (!p) {
		if (find_dev(&d->c, path, sizeof(path)) != 0)
			return -1;
		p = path;
	}
	fd = open(p, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return fd;
	say("reading %s (%s)", p, d->c.dev ? "given" : d->c.name);
	/* The clock is this open file's own setting; nothing is written to the device. */
	d->read_time = 0;
	if (ioctl(fd, EVIOCSCLOCKID, &clk) && !ioctl(fd, EVIOCGVERSION, &ver)) {
		say("%s keeps the wall clock (%s): presses are timed as they are read", p, strerror(errno));
		d->read_time = 1;
	}
	return fd;
}

static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

static double exit_wait(const struct daemon *d)
{
	long s = d->c.hook_max_s + 6;

	return s < EXIT_WAIT_MAX ? s : EXIT_WAIT_MAX;
}

/* Run the wake hook to its end (bounded), for the exit path. */
static void wake_before_exit(struct daemon *d)
{
	double t0 = mono_s();

	if (d->hook_pid) {
		while (d->hook_pid && mono_s() - t0 < exit_wait(d)) {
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
	while (d->hook_pid && mono_s() - t0 < exit_wait(d)) {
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

/* auto_step() through whole evenings: one look a second, the reading as given. */
struct day {
	struct autos k;
	struct look l;
	int asleep;
	enum kind kind;
	int64_t off_from, now;
	int acts[8], n;         /* what it did, and when (s) */
	int64_t at[8];
	int64_t since;          /* the sensor's own time, which a lost reading does not change */
	enum worn sensor;
};

static void day_run(struct day *d, enum worn w, int seconds)
{
	if (w != WORN_UNKNOWN && w != d->sensor) {
		d->sensor = w;
		d->since = d->now;
	}
	d->l.worn = w;
	while (seconds--) {
		enum act a;

		d->l.since = w == WORN_UNKNOWN ? d->now : d->since;
		a = auto_step(&d->k, &d->l, d->asleep, d->kind, d->off_from, d->now);
		if (a != ACT_NONE && d->n < 8) {
			d->acts[d->n] = a;
			d->at[d->n++] = d->now / 1000;
		}
		if (a == ACT_LIGHT || a == ACT_PAUSE) {
			if (!d->asleep)
				d->off_from = d->l.since > d->k.entered ? d->l.since : d->k.entered;
			d->asleep = 1;
			d->kind = a == ACT_LIGHT ? LIGHT : PAUSED;
		} else if (a == ACT_WAKE) {
			d->asleep = 0;
		}
		d->now += 1000;
	}
}

static void day_key(struct day *d)
{
	d->asleep = !d->asleep;
	d->kind = KEYED;
}

static struct day day_new(enum runs runs, int held)
{
	struct day d = { .now = 1000000, .l = { .on = 1, .light_ms = 30000, .end_ms = 300000, .runs = runs, .held = held } };

	d.sensor = d.l.worn = WORN_ON;
	d.since = d.now;
	return d;
}

static int selftest_auto(void)
{
	struct day d;
	struct look l;
	int64_t s;
	int bad = 0;

#define T(cond) do { if (!(cond)) { fprintf(stderr, "selftest: FAIL %s:%d %s\n", __func__, __LINE__, #cond); bad++; } } while (0)
	/* Taken off at 1010 s: light at 30 s, nothing deeper however long; being put on wakes it hours later */
	d = day_new(RUNS_NONE, 0);
	day_run(&d, WORN_ON, 10);
	day_run(&d, WORN_OFF, 7200);
	T(d.n == 1 && d.acts[0] == ACT_LIGHT && d.at[0] == 1040);
	day_run(&d, WORN_ON, 5);
	T(d.n == 2 && d.acts[1] == ACT_WAKE && d.at[1] == 8211 && !d.asleep);
	/* Off for 29 s, on for a moment, off again: the time starts again */
	d = day_new(RUNS_NONE, 0);
	day_run(&d, WORN_OFF, 29);
	day_run(&d, WORN_ON, 1);
	day_run(&d, WORN_OFF, 29);
	T(d.n == 0);
	/* A lost reading never starts a sleep, and starts the time again though the sensor never changed */
	day_run(&d, WORN_UNKNOWN, 3600);
	T(d.n == 0);
	day_run(&d, WORN_OFF, 29);
	T(d.n == 0);
	day_run(&d, WORN_OFF, 2);
	T(d.n == 1 && d.acts[0] == ACT_LIGHT);
	/* Lost in the light sleep: no wake by it */
	day_run(&d, WORN_UNKNOWN, 300);
	T(d.n == 1);
	/* A game: paused at 30 s, ended at 5 min; put on before that it wakes */
	d = day_new(RUNS_GAMES, 0);
	day_run(&d, WORN_OFF, 301);
	T(d.n == 2 && d.acts[0] == ACT_PAUSE && d.at[0] == 1030 && d.acts[1] == ACT_LIGHT && d.at[1] == 1300);
	d = day_new(RUNS_GAMES, 0);
	day_run(&d, WORN_OFF, 200);
	day_run(&d, WORN_ON, 600);
	T(d.n == 2 && d.acts[1] == ACT_WAKE);
	/* With a hold nothing is ended while it lasts, and what was kept ends with it */
	d = day_new(RUNS_GAMES, 1);
	day_run(&d, WORN_OFF, 7200);
	T(d.n == 1 && d.acts[0] == ACT_PAUSE);
	d.l.held = 0;
	day_run(&d, WORN_OFF, 1);
	T(d.n == 2 && d.acts[1] == ACT_LIGHT);
	/* SteamVR, an installed program: nothing at 30 s, ended at 5 min, or kept in the dark with a hold */
	d = day_new(RUNS_OTHER, 0);
	day_run(&d, WORN_OFF, 301);
	T(d.n == 1 && d.acts[0] == ACT_LIGHT && d.at[0] == 1300);
	d = day_new(RUNS_OTHER, 1);
	day_run(&d, WORN_OFF, 3600);
	T(d.n == 1 && d.acts[0] == ACT_PAUSE && d.at[0] == 1300);
	/* The key: put on, covered in a bag or left lying, nothing but the key wakes it */
	d = day_new(RUNS_NONE, 0);
	day_run(&d, WORN_ON, 10);
	day_key(&d);
	day_run(&d, WORN_ON, 60);
	day_run(&d, WORN_OFF, 600);
	day_run(&d, WORN_ON, 3600);
	T(d.n == 0 && d.asleep);
	day_key(&d);
	day_run(&d, WORN_OFF, 31);
	T(d.n == 1 && d.acts[0] == ACT_LIGHT);
	/* Woken by the key on the table: 30 s again, not at once */
	d = day_new(RUNS_NONE, 0);
	day_run(&d, WORN_OFF, 100);
	day_key(&d);
	day_run(&d, WORN_OFF, 30);
	T(d.n == 1 && !d.asleep);
	day_run(&d, WORN_OFF, 1);
	T(d.n == 2 && d.acts[1] == ACT_LIGHT);
	/* The setting off: nothing, however long */
	d = day_new(RUNS_NONE, 0);
	d.l.on = 0;
	day_run(&d, WORN_OFF, 7200);
	T(d.n == 0);

	T(worn_parse("off 5000 9000\n", 10000, &s) == WORN_OFF && s == 5000);
	T(worn_parse("on 5000 9000\n", 10000, &s) == WORN_ON);
	T(worn_parse("unknown 5000 9000\n", 10000, &s) == WORN_UNKNOWN);
	T(worn_parse("off 5000 9000\n", 9000 + WORN_STALE_MS + 1, &s) == WORN_UNKNOWN);
	T(worn_parse("off 5000 20000\n", 10000, &s) == WORN_UNKNOWN);  /* from another boot */
	T(worn_parse("off 5000\n", 10000, &s) == WORN_UNKNOWN && worn_parse("", 10000, &s) == WORN_UNKNOWN);

	T(auto_parse("", &l) == 0 && l.on && l.light_ms == 30000 && l.end_ms == 300000);
	T(auto_parse("off\n", &l) == 0 && !l.on);
	auto_parse("off 30\r\n", &l);
	T(!l.on);
	T(auto_parse("on\n", &l) == 0 && l.on && l.light_ms == 30000);
	T(auto_parse("on 60 900\n", &l) == 0 && l.light_ms == 60000 && l.end_ms == 900000);
	T(auto_parse("on 600\n", &l) == 0 && l.light_ms == 600000 && l.end_ms == 600000);
	T(auto_parse("on 60 30\n", &l) < 0 && l.on && l.light_ms == 30000 && l.end_ms == 300000);
	T(auto_parse("on soon\n", &l) < 0 && auto_parse("maybe\n", &l) < 0 && auto_parse("on 0\n", &l) < 0);
#undef T
	return bad;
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
	bad += selftest_auto();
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
		"                [--auto-file FILE] [--worn-file FILE] [--awake-file FILE] [--cgroup-dir DIR]\n"
		"                [--gap-ms N] [--hook-max-s N] [--seconds N] [--exit-on-eof]\n"
		"                [--devices FILE] [--dev-dir DIR]\n"
		"       oqvr-sleepd --vt blank|unblank|state [--vt-dev PATH]\n"
		"       oqvr-sleepd --hold take NAME SECONDS REASON | release NAME | list | active\n"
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
			    .worn_file = WORN_DEFAULT, .cgroup_dir = CGROUP_DEFAULT,
			    .short_max_ms = 800, .return_min_ms = RETURN_MIN_DEFAULT,
			    .return_max_ms = RETURN_MAX_DEFAULT, .gap_ms = 1500, .hook_max_s = HOOK_MAX_DEFAULT };
	if (argc >= 3 && !strcmp(argv[1], "--vt")) {
		if (argc == 3)
			return vt_cmd(argv[2], "/dev/tty0");
		if (argc == 5 && !strcmp(argv[3], "--vt-dev"))
			return vt_cmd(argv[2], argv[4]);
		usage();
	}
	if (argc >= 2 && !strcmp(argv[1], "--hold"))
		return hold_cmd(argc - 2, argv + 2);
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
		else if (!strcmp(a, "--auto-file")) d.c.auto_file = v;
		else if (!strcmp(a, "--awake-file")) d.c.awake_file = v;
		else if (!strcmp(a, "--worn-file")) d.c.worn_file = v;
		else if (!strcmp(a, "--cgroup-dir")) d.c.cgroup_dir = v;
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
	d.woke = -1e9;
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
		auto_tick(&d);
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
				/* A press whose release never comes */
				if (d.cue == 1)
					cue_set(&d, 0);
				d.cue = 0;
				d.press_us = -1;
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
		while (d.hook_pid && mono_s() - t0 < exit_wait(&d)) {
			reap(&d);
			usleep(50000);
		}
	}
	say("exit: state %s%s", state_name[d.st], d.wake_failed ? " (wake failed)" : "");
	return 0;
}
