// SPDX-License-Identifier: GPL-3.0-or-later
// The starter: pid 1 on Android's own kernel, without Android. README.md says what it is for.
//
// Modes (/etc/starter.conf in the image; tools/starter-image.py writes it):
//   probe  a USB shell and a report. Nothing is changed and nothing is started
//   hand   the same, and `starter jump` may start Linux from the shell
//   auto   Linux by itself: the battery, the power-on choice, the count of failed starts, the jump
//
// It never opens a watchdog (the kernel feeds the hardware's by itself; opening one hands that duty to us), makes no node
// for a storage device but the partitions auto reads, and mounts none.
#include "starter.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>

#define SHELL_PORT 23
#define REPORT_PORT 2300
#define STOP_PERCENT 10         // these three are the stops of Linux on the headset
#define STOP_MILLIVOLT 3500
#define STOP_DECICELSIUS 590
#define START_DECICELSIUS 540   // Linux starts below this only

#ifdef STARTER_TEST
#define COOL_SECONDS 1
#else
#define COOL_SECONDS 5
#endif

struct conf conf = { .mode = "probe" };

static void conf_read(void)
{
	struct buf b;
	int n = 0;

	if (!read_all(P("/etc/starter.conf"), 4096, &b))
		return;
	for (char *l = strtok((char *)b.p, "\n"); l; l = strtok(NULL, "\n")) {
		if (!strncmp(l, "mode ", 5))
			snprintf(conf.mode, sizeof conf.mode, "%s", l + 5);
		else if (!strncmp(l, "misc ", 5))
			snprintf(conf.misc, sizeof conf.misc, "%s", l + 5);
		else if (!strncmp(l, "system ", 7) && n < 2)
			snprintf(conf.system[n++], sizeof conf.system[0], "%s", l + 7);
	}
	free(b.p);
	if (strcmp(conf.mode, "hand") && strcmp(conf.mode, "auto"))
		strcpy(conf.mode, "probe");
}

// "PARTLABEL=name": a partition, read only. Anything else: a file.
static const char *label(const char *place) { return strncmp(place, "PARTLABEL=", 10) ? NULL : place + 10; }

static int open_place(const char *place, uint64_t *size)
{
	struct stat st;
	int fd;

	if (label(place))
		return open_partition(label(place), size);
	fd = open(P("%s", place), O_RDONLY | O_CLOEXEC);
	*size = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) ? st.st_size : 0;
	return fd;
}

// --- the start of Linux
// As the app gives it: Android's gauge driver's answer, and only with a pack it has checked.
static int pack_age(void)
{
	char s[32];

	if (strcmp(read_line(P("/sys/class/power_supply/battery/rblt_state"), s, sizeof s), "1"))
		return -1;
	read_line(P("/sys/class/power_supply/bq27z561-0/fct_state"), s, sizeof s);
	return s[0] >= '0' && s[0] <= '4' && !s[1] ? s[0] - '0' : -1;
}

// Returns only with the reason why Linux did not start.
static const char *jump(const char *place, const char *words)
{
	char model[64], name[128], panel[96], dir[512], chip[64], args[256];
	struct system s;
	struct secure sec;
	struct buf kernel, initrd, tree, built;
	struct tree_in in = { .panel = panel, .pack_age = pack_age() };
	uint64_t size = 0;
	const char *why;
	int fd;

	if (strncmp(read_line(P("/proc/device-tree/model"), model, sizeof model), "Hollywood", 9))
		return "this is not a Quest 2";
	if (!panel_find(name, sizeof name, panel, sizeof panel)) {
		say("panel: %s", *name ? name : "no name");
		return "Linux does not know this display panel";
	}
	fd = open_place(place, &size);
	// the loader's window: 52 MiB, of which 2 MiB each for the initramfs and the device tree
	if ((why = system_open(fd, size, &s)) || (why = system_part(&s, "kernel", 48 << 20, &kernel)) ||
	    (why = system_part(&s, "initramfs", 2 << 20, &initrd)) ||
	    (why = system_part(&s, "dtb", (2 << 20) - 4096, &tree))) {
		if (fd >= 0)
			close(fd);
		return why;
	}
	close(fd);
	say("system %s (%s) from %s", s.version, s.release, place);
	if ((why = loader_pick(dir, sizeof dir)))
		return why;
	snprintf(args, sizeof args, "%s%s%s%s", words, *words && label(place) ? " " : "",
		 label(place) ? "oqvr_system=" : "", label(place) ? label(place) : "");
	in.bootargs = *args ? args : NULL;
	in.initrd_len = initrd.n;
	// a storage chip that answers Linux only after its power was off for a moment
	read_line(P("/sys/block/sda/device/model"), chip, sizeof chip);
	in.storage_power_cycle = strstr(chip, "HN8T05BZGKX015");
	if (!save(P(STAGE "/qkx-Image"), kernel.p, kernel.n) || !save(P(STAGE "/qkx-initramfs"), initrd.p, initrd.n))
		return "no room in RAM for Linux";
	if ((why = display_off()))
		return why;
	say("display off");
	// last, so that nothing after it can give the secure side more
	if ((why = secure_list(dir, &sec)))
		return why;
	say("secure memory: %d ranges, %d pools", sec.ranges.n, sec.pools.n);
	in.secure = sec.ranges;
	if ((why = tree_build(&tree, &in, &built)) || (why = tree_keeps(&built, &sec.ranges)) ||
	    (why = tree_keeps(&built, &sec.pools)))
		return why;
	if (!save(P(STAGE "/qkx-boot.dtb"), built.p, built.n))
		return "no room in RAM for Linux";
	say("jump");
	return loader_jump(dir);
}

// --- auto
static const char *choice_get(struct choice *c)
{
	uint64_t size;
	int fd = open_place(conf.misc, &size);
	const char *why = choice_read(fd, c);

	if (fd >= 0)
		close(fd);
	return why;
}

static const char *choice_put(enum req want, int starts)
{
	if (label(conf.misc))                           // only a file can be written so far (choice.c)
		return "misc is not open for writing in this build";
	return choice_write(P("%s", conf.misc), want, starts);
}

// Android from now on. While a request stands a restart only leads back here: then the headset goes off instead.
static void to_android(const char *why)
{
	struct choice c;
	const char *e = choice_get(&c);

	if (!e && c.kind == REQ_OURS)
		e = choice_put(REQ_NONE, 0);
	else if (!e && c.kind == REQ_OTHER)
		e = "misc holds a request of Android's";
	if (e) {
		say("%s", e);
		power_off(why);
	}
	restart(why);
}

static const char *battery_stop(const struct battery *b, int hot)
{
	static char why[96];

	snprintf(why, sizeof why, "battery %d %%, %d mV, %d.%d C (needs %d %%, %d mV, below %d C)", b->percent, b->millivolt,
		 b->decicelsius / 10, abs(b->decicelsius % 10), STOP_PERCENT, STOP_MILLIVOLT, hot / 10);
	return b->percent < STOP_PERCENT || b->millivolt < STOP_MILLIVOLT || b->decicelsius >= hot ? why : NULL;
}

// Before a start. Three readings in a row, a second apart, say the same: one bad reading ends nothing.
static const char *battery_check(bool *readable, bool *hot)
{
	const char *why = NULL;
	struct battery b;

	*hot = true;
	for (int i = 0; i < 3; i++) {
		if (i)
			sleep(1);
		battery_read(&b);
		*readable = b.ok;
		*hot &= b.ok && b.decicelsius >= START_DECICELSIUS;
		why = b.ok ? battery_stop(&b, START_DECICELSIUS) : "the battery cannot be read";
		if (!why)
			return NULL;
	}
	return why;
}

// Too hot with a charger in: switched off, the bootloader would only start this kernel again. So it waits, as idle as it can be
// while the fan runs; the fan's driver stops it in the kernel's own suspend.
static void cool(const char *what, bool unknown)
{
	const char *why = display_off();
	bool silent = false;
	struct battery b;

	say("%s: too hot. Waiting on the charger with the fan on until it is below %d C; the power key starts nothing before%s%s", what,
	    START_DECICELSIUS / 10, why ? "; " : "", why ? why : "");
	fan_keep();
	for (int away = 0;;) {
		fan_run(true);
		sleep(COOL_SECONDS);
		away = charger_present(unknown) ? 0 : away + 1;
		if (away >= 2)
			power_off("charger removed, and the battery was too hot");
		battery_read(&b);
		if (b.ok == silent) {
			silent = !b.ok;
			say(silent ? "the battery cannot be read: still waiting with the fan on" : "the battery can be read again");
		}
		if (b.ok && b.decicelsius < START_DECICELSIUS)
			break;
	}
	fan_run(false);
	say("battery at %d.%d C: going on", b.decicelsius / 10, abs(b.decicelsius % 10));
}

// Switched off with a charger: the bootloader starts this kernel to charge, and its charger driver does that by itself.
// Linux starts at a press of the power key; without a charger the headset goes off again.
static void charge(void)
{
	struct pollfd p[32];
	struct dirent *e;
	DIR *d = opendir(P("/dev/input"));
	int n = 0, away = 0, hot = 0;
	const char *why = display_off();
	bool pressed = false;

	say("charging, Linux waits for the power key%s%s", why ? "; " : "", why ? why : "");
	fan_keep();
	while (d && n < 32 && (e = readdir(d)))
		if (!strncmp(e->d_name, "event", 5) &&
		    (p[n].fd = open(P("/dev/input/%s", e->d_name), O_RDONLY | O_NONBLOCK | O_CLOEXEC)) >= 0)
			p[n++].events = POLLIN;
	if (d)
		closedir(d);
	for (long last = 0; !pressed; ) {
		struct input_event ev;
		struct battery b;

		poll(p, n, 1000);
		for (int i = 0; i < n; i++)
			while (read(p[i].fd, &ev, sizeof ev) == sizeof ev)
				pressed |= ev.type == EV_KEY && ev.code == KEY_POWER && ev.value == 1;
		if (pressed || last == uptime_s())      // the rest once a second, however many events come
			continue;
		last = uptime_s();
		away = charger_present(true) ? 0 : away + 1;
		if (away >= 5)
			power_off("charger removed");
		battery_read(&b);
		hot = b.ok && b.decicelsius >= STOP_DECICELSIUS ? hot + 1 : 0;
		if (hot >= 3) {
			cool(battery_stop(&b, STOP_DECICELSIUS), true);
			hot = away = 0;
			for (int i = 0; i < n; i++)     // keys pressed meanwhile
				while (read(p[i].fd, &ev, sizeof ev) == sizeof ev)
					;
		}
	}
	while (n)
		close(p[--n].fd);
}

static bool charger_boot(void)
{
	char mode[32];

	return cmdline_word("androidboot.mode", mode, sizeof mode) && !strcmp(mode, "charger");
}

static void auto_start(void)
{
	struct choice c;
	const char *why, *words = "";
	bool readable, hot;

	for (;;) {
		if (charger_boot())
			charge();
		why = battery_check(&readable, &hot);
		if (!why || !hot || !charger_present(false))
			break;
		cool(why, false);       // then as before: a start goes on, a charging start waits for the key again
	}
	if (why && readable)
		power_off(why);         // the choice stays: Linux again once it is charged or cool
	if (why)
		to_android(why);
	if ((why = choice_get(&c)))
		power_off(why);         // whether a restart ends in Android cannot be known
	if (c.kind == REQ_OURS) {
		if (c.starts >= STARTS_MAX)
			to_android("Linux did not come up twice");
		if ((why = choice_put(REQ_OURS, c.starts + 1)))
			to_android(why);        // never a start that is not counted
		say("start %d of %d", c.starts + 1, STARTS_MAX);
	} else if (c.kind == REQ_OTHER) {
		say("a request of Android's: %s", c.command);
		// only without a recovery of Android's in the image: Linux shows it, and nothing here changes it
		words = strstr(c.args, "--wipe_data") ? "oqvr_android_request=wipe" : "oqvr_android_request=other";
	}
	why = "no system";
	for (int i = 0; i < 2 && *conf.system[i]; i++) {
		why = jump(conf.system[i], words);
		say("%s: %s", conf.system[i], why);
	}
	if (c.kind == REQ_OTHER)
		power_off(why);         // a restart would only lead back here
	restart(why);                   // one failed start more; without a request this is Android
}

// --- the shell and the report over USB
static void serve(int s, bool shell)
{
	struct sockaddr_in a;
	socklen_t n = sizeof a;
	char from[INET_ADDRSTRLEN] = "";
	int c = accept4(s, (struct sockaddr *)&a, &n, SOCK_CLOEXEC);

	if (c < 0)
		return;
	inet_ntop(AF_INET, &a.sin_addr, from, sizeof from);
	if (!strcmp(from, USB_PC) && !fork()) {         // the PC on the cable, nobody it routes for
		dup2(c, 0), dup2(c, 1), dup2(c, 2);
		signal(SIGCHLD, SIG_DFL);
		if (shell && !gauge_ok())
			dprintf(1, NO_GAUGE "\r\n");
		if (shell)
			execl("/bin/busybox", "telnetd", "-i", "-l", "/bin/sh", NULL);
		else if (!access(RUN "/report.txt", F_OK))
			execl("/bin/busybox", "cat", RUN "/report.txt", NULL);
		else
			dprintf(1, "not ready yet\n");
		_exit(1);
	}
	close(c);
}

static void usb_job(void)
{
	const char *why = usb_up();
	struct pollfd p[2];

	if (why) {
		say("USB: %s", why);
		return;
	}
	signal(SIGCHLD, SIG_IGN);
	p[0] = (struct pollfd){ usb_listen(SHELL_PORT), POLLIN, 0 };
	p[1] = (struct pollfd){ usb_listen(REPORT_PORT), POLLIN, 0 };
	say("ready: telnet " USB_SELF "%s", p[0].fd < 0 || p[1].fd < 0 ? " (a port is missing)" : "");
	for (;;) {
		if (poll(p, 2, -1) < 0)
			continue;
		if (p[0].revents)
			serve(p[0].fd, true);
		if (p[1].revents)
			serve(p[1].fd, false);
	}
}

static void report_job(void)
{
	FILE *f = fopen(RUN "/report.new", "w");

	if (!f)
		return;
	report(f);
	fclose(f);
	rename(RUN "/report.new", RUN "/report.txt");
	say("report ready");
}

// --- pid 1
static void node_from(const char *sys, const char *dev)
{
	unsigned int a, b;
	char s[32];

	if (sscanf(read_line(sys, s, sizeof s), "%u:%u", &a, &b) == 2)
		mknod(dev, S_IFCHR | 0600, makedev(a, b));
}

// The first thing in auto: a request of Android's goes to Android's recovery, which must find nothing of ours in use.
static void android_first(char **argv, char **envp)
{
	struct choice c;

	mkdir("/dev", 0755);
	mknod("/dev/kmsg", S_IFCHR | 0600, makedev(1, 11));
	mkdir("/run", 0755), mkdir(RUN, 0700);
	mkdir("/proc", 0755), mkdir("/sys", 0755);
	mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	mount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	conf_read();
	c.kind = REQ_NONE;
	if (!strcmp(conf.mode, "auto") && choice_get(&c))
		c.kind = REQ_NONE;              // said when the start reads it again
	umount("/sys"), umount("/proc");
	if (c.kind == REQ_OTHER)
		say("%s", recovery_start(argv, envp));
}

static void prepare(void)
{
	static const struct { const char *name; int a, b; } fixed[] = {
		{ "/dev/null", 1, 3 }, { "/dev/zero", 1, 5 }, { "/dev/random", 1, 8 }, { "/dev/urandom", 1, 9 },
		{ "/dev/kmsg", 1, 11 }, { "/dev/tty", 5, 0 }, { "/dev/ptmx", 5, 2 } };
	static const char *const dirs[] = { "/proc", "/sys", "/dev", "/dev/pts", "/dev/dri", "/dev/input", "/run", "/tmp",
					    "/data", "/data/local" };
	struct dirent *e;
	DIR *d;
	int fd;

	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++)
		mkdir(dirs[i], 0755);
	mkdir(STAGE, 0700);
	mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	mount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	for (size_t i = 0; i < sizeof fixed / sizeof *fixed; i++)
		mknod(fixed[i].name, S_IFCHR | 0600, makedev(fixed[i].a, fixed[i].b));
	mount("devpts", "/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC, "mode=600,ptmxmode=600");
	mount("run", "/run", "tmpfs", MS_NOSUID, "mode=755,size=16m");
	// a whole system image fits, for a start by hand before there is a partition of ours
	mount("tmp", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=700,size=1100m");
	mkdir(RUN, 0700);
	fd = open("/dev/null", O_RDWR);
	dup2(fd, 0), dup2(fd, 1), dup2(fd, 2);
	if (fd > 2)
		close(fd);
	node_from("/sys/class/misc/ion/dev", "/dev/ion");
	node_from("/sys/class/drm/card0/dev", "/dev/dri/card0");
	d = opendir("/sys/class/input");
	while (d && (e = readdir(d)))
		if (!strncmp(e->d_name, "event", 5)) {
			char s[300], n[300];

			snprintf(s, sizeof s, "/sys/class/input/%s/dev", e->d_name);
			snprintf(n, sizeof n, "/dev/input/%s", e->d_name);
			node_from(s, n);
		}
	if (d)
		closedir(d);
	umask(077);
}

static pid_t job(void (*f)(void))
{
	pid_t p = fork();

	if (!p) {
		f();
		_exit(0);
	}
	return p;
}

static _Noreturn void init(char **argv, char **envp)
{
	bool is_auto;
	pid_t start = 0;
	int bad = 0;

	say_kmsg = true;
	android_first(argv, envp);
	setenv("PATH", "/bin", 1);
	setenv("HOME", "/", 1);
	prepare();
	say("mode %s, up %ld s", conf.mode, uptime_s());
	is_auto = !strcmp(conf.mode, "auto");
	job(usb_job);
	if (is_auto)
		start = job(auto_start);
	else
		job(report_job);
	for (;; sleep(is_auto ? 5 : 1)) {
		struct battery b;
		const char *why;
		pid_t p;

		while ((p = waitpid(-1, NULL, WNOHANG)) > 0)
			if (p == start)                 // it ends in a jump, a restart or power off, or it broke
				restart("the start of Linux broke off");
		if (is_auto)                            // the start watches the battery itself
			continue;
		battery_read(&b);
		why = b.ok ? battery_stop(&b, STOP_DECICELSIUS) : NULL;
		bad = why ? bad + 1 : 0;
		if (bad >= 3)
			power_off(why);
	}
}

static int usage(void)
{
	printf("starter report             what this kernel looks like\n"
	       "starter status             battery and temperature, one line\n"
	       "starter selfcheck          whether a loader fits this kernel\n"
	       "starter secure             the memory the secure side holds\n"
	       "starter jump PLACE         start Linux from a system image: a file, or PARTLABEL=name\n"
	       "starter choice FILE ...    the power-on choice, in a copy of misc\n"
	       "starter restart | off\n"
	       "mode: %s\n", conf.mode);
	return 2;
}

int main(int argc, char **argv, char **envp)
{
	const char *verb = argc > 1 ? argv[1] : "", *why = NULL;
	char dir[512];

	if (getpid() == 1)
		init(argv, envp);
	conf_read();
	if (!strcmp(verb, "report")) {
		report(stdout);
	} else if (!strcmp(verb, "status")) {
		status(stdout);
	} else if (!strcmp(verb, "selfcheck")) {
		why = loader_pick(dir, sizeof dir);
	} else if (!strcmp(verb, "secure")) {
		struct secure sec;

		if (!(why = loader_pick(dir, sizeof dir)) && !(why = secure_list(dir, &sec))) {
			printf("%d ranges, %d pools\n", sec.ranges.n, sec.pools.n);
			for (int i = 0; i < sec.ranges.n + sec.pools.n; i++) {
				struct range *r = i < sec.ranges.n ? &sec.ranges.v[i] : &sec.pools.v[i - sec.ranges.n];

				printf("%s %#llx-%#llx\n", i < sec.ranges.n ? "secure" : "pool", (unsigned long long)r->lo,
				       (unsigned long long)r->hi);
			}
		}
	} else if (!strcmp(verb, "jump") && argc == 3) {
		why = "starting Linux is off in this image";
		if (!strcmp(conf.mode, "hand"))
			why = jump(argv[2], ""), fan_keep();    // the display may be off now, and the shell goes on
	} else if (!strcmp(verb, "choice")) {
		return choice_main(argc - 1, argv + 1);
	} else if (!strcmp(verb, "restart")) {
		restart("asked");
	} else if (!strcmp(verb, "off")) {
		power_off("asked");
#ifdef STARTER_TEST
	} else if (!strcmp(verb, "auto")) {
		struct choice c;

		if (!choice_get(&c) && c.kind == REQ_OTHER)
			say("%s", recovery_start(argv, envp));
		auto_start();
#endif
	} else {
		return usage();
	}
	if (why) {
		fprintf(stderr, "starter: %s\n", why);
		return 1;
	}
	return 0;
}
