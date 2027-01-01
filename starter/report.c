// SPDX-License-Identifier: GPL-3.0-or-later
// What Android's kernel looks like without Android. Reads only. The headset's serial number is on the command line and in
// the kernel log: neither goes in whole.
#include "starter.h"
#include <dirent.h>
#include <fnmatch.h>
#include <stdlib.h>
#include <string.h>
#include <sys/klog.h>
#include <sys/utsname.h>
#include <unistd.h>

static int by_name(const struct dirent **a, const struct dirent **b) { return strcmp((*a)->d_name, (*b)->d_name); }

typedef void each_f(FILE *, const char *dir, const char *name);
static void each(const char *dir, each_f *f, FILE *out)
{
	struct dirent **e;
	char path[400];
	int n;

	snprintf(path, sizeof path, "%s", P("%s", dir));
	n = scandir(path, &e, NULL, by_name);
	if (n <= 2)
		fprintf(out, "  none (%s)\n", dir);
	for (int i = 0; i < n; i++) {
		if (e[i]->d_name[0] != '.')
			f(out, path, e[i]->d_name);
		free(e[i]);
	}
	if (n >= 0)
		free(e);
}

// The files FILES (space separated) of DIR/NAME that can be read, on one line.
static void facts(FILE *out, const char *dir, const char *name, const char *files)
{
	char list[200], path[700], v[128];

	fprintf(out, "  %-28s", name);
	snprintf(list, sizeof list, "%s", files);
	for (char *k = strtok(list, " "); k; k = strtok(NULL, " ")) {
		snprintf(path, sizeof path, "%.400s/%.200s/%s", dir, name, k);
		if (*read_line(path, v, sizeof v))
			fprintf(out, " %s=%s", k, v);
	}
	fputc('\n', out);
}

static void supply(FILE *o, const char *d, const char *n)
{
	facts(o, d, n, "online present status health capacity voltage_now current_now temp");
}
static void zone(FILE *o, const char *d, const char *n)
{
	if (!strncmp(n, "thermal_zone", 12))
		facts(o, d, n, "type temp");
}
static void cooler(FILE *o, const char *d, const char *n)
{
	if (!strncmp(n, "cooling_device", 14))
		facts(o, d, n, "type cur_state max_state");
}
static void rail(FILE *o, const char *d, const char *n)
{
	char s[32], p[600];

	snprintf(p, sizeof p, "%.400s/%.100s/state", d, n);
	if (!strcmp(read_line(p, s, sizeof s), "enabled"))
		facts(o, d, n, "name num_users microvolts");
}
static void drm(FILE *o, const char *d, const char *n) { facts(o, d, n, "status enabled dpms modes"); }
static void light(FILE *o, const char *d, const char *n)
{
	facts(o, d, n, "brightness actual_brightness max_brightness bl_power");
}

static void group(FILE *o, const char *d, const char *n)
{
	char p[600];
	struct dirent **e;
	int k;

	snprintf(p, sizeof p, "%.400s/%.100s/devices", d, n);
	k = scandir(p, &e, NULL, by_name);
	fprintf(o, "  %s:", n);
	for (int i = 0; i < k; i++) {
		if (e[i]->d_name[0] != '.')
			fprintf(o, " %s", e[i]->d_name);
		free(e[i]);
	}
	if (k >= 0)
		free(e);
	fputc('\n', o);
}

static void part(FILE *o, const char *d, const char *n)
{
	char p[600], *name;
	struct buf u;
	long s = 0;

	snprintf(p, sizeof p, "%.400s/%.100s/uevent", d, n);
	if (!read_all(p, 4096, &u))
		return;
	name = strstr((char *)u.p, "PARTNAME=");
	snprintf(p, sizeof p, "%.400s/%.100s/size", d, n);
	if (name && read_num(p, &s))
		fprintf(o, "  %-8s %-24.*s %ld KiB\n", n, (int)strcspn(name + 9, "\n"), name + 9, s / 2);
	free(u.p);
}

static void driver_of(const char *path, char *out, size_t n)
{
	char to[300], *slash;
	ssize_t k = readlink(path, to, sizeof to - 1);

	to[k < 0 ? 0 : k] = 0;
	slash = strrchr(to, '/');
	snprintf(out, n, "%.120s", slash ? slash + 1 : to);
}

static bool list_unbound;
static void device(FILE *o, const char *d, const char *n)
{
	char p[700], drv[128];

	snprintf(p, sizeof p, "%.400s/%.200s/driver", d, n);
	driver_of(p, drv, sizeof drv);
	if (!*drv == list_unbound)
		fprintf(o, "  %s %s\n", n, drv);
}

// What the loader insists on, and what a start needs besides.
static void needed(FILE *o)
{
	static const char *const dev[] = {
		"platform/devices/3d00000.qcom,kgsl-3d0", "platform/devices/17c10000.qcom,wdt",
		"platform/devices/a600000.dwc3", "platform/devices/8c0000.qcom,qupv3_2_geni_se", "spi/devices/spi1.0",
		"platform/devices/1d84000.ufshc", "platform/devices/ae00000.qcom,mdss_mdp",
		"platform/devices/15000000.apps-smmu" };
	char drv[128];

	for (size_t i = 0; i < sizeof dev / sizeof *dev; i++) {
		driver_of(P("/sys/bus/%s/driver", dev[i]), drv, sizeof drv);
		fprintf(o, "  %-46s %s\n", dev[i], *drv ? drv :
			access(P("/sys/bus/%s", dev[i]), F_OK) ? "NOT THERE" : "NO DRIVER");
	}
}

// What tools/starter-watch.py follows. The chip's temperature: the hottest sensor on its processors and GPU. Other zones of
// Android's kernel are not all temperatures.
void status(FILE *o)
{
	struct battery b;
	long hot = -1, t;
	char type[64];

	battery_read(&b);
	for (int i = 0; i < 120; i++) {
		read_line(P("/sys/class/thermal/thermal_zone%d/type", i), type, sizeof type);
		if ((!strncmp(type, "cpu", 3) || !strncmp(type, "gpu", 3)) &&
		    read_num(P("/sys/class/thermal/thermal_zone%d/temp", i), &t) && t > hot)
			hot = t;
	}
	fprintf(o, "status up=%ld", uptime_s());
	if (b.ok)
		fprintf(o, " percent=%d mv=%d ma=%d pack=%.1f", b.percent, b.millivolt, b.milliamp, b.decicelsius / 10.0);
	if (hot >= 0)
		fprintf(o, " chip=%.1f", hot / 1000.0);
	fprintf(o, "\n");
}

// Every word's name; the value only of those that cannot name this headset.
static void command_line(FILE *o)
{
	static const char *const show[] = {
		"msm_drm.dsi_display0", "androidboot.hardware.revision", "androidboot.slot_suffix", "androidboot.mode",
		"androidboot.verifiedbootstate", "androidboot.dtbo_idx", "androidboot.dtb_idx",
		"androidboot.force_normal_boot", "console", "mem", "init", "root", "rdinit", "msm_poweroff.download_mode",
		"panic", "loglevel" };
	struct buf b;

	if (!read_all(P("/proc/cmdline"), 16384, &b))
		return;
	fputc(' ', o);
	for (char *w = strtok((char *)b.p, " \n"); w; w = strtok(NULL, " \n")) {
		size_t k = strcspn(w, "=");
		bool full = !w[k];

		for (size_t i = 0; i < sizeof show / sizeof *show; i++)
			full |= strlen(show[i]) == k && !strncmp(w, show[i], k);
		if (full)
			fprintf(o, " %s", w);
		else
			fprintf(o, " %.*s=...", (int)k, w);
	}
	fputc('\n', o);
	free(b.p);
}

static void log_lines(FILE *o)
{
	static const char *const want[] = { "cont_splash", "arm-smmu", "firmware", "Power-on reason", "Power-off reason",
		"dwc3", "quest_kexec", "starter:", "rror", "ailed", "imeout", "timed out" };
	static char log[4 << 20];
	int n = klogctl(3, log, sizeof log - 1), left = 200;

	log[n < 0 ? 0 : n] = 0;
	for (char *l = strtok(log, "\n"); l && left; l = strtok(NULL, "\n")) {
		if (strcasestr(l, "serial") || strstr(l, "socinfo") || strstr(l, "ommand line"))
			continue;
		for (size_t i = 0; i < sizeof want / sizeof *want; i++)
			if (strstr(l, want[i])) {
				fprintf(o, "  %.300s\n", l);
				left--;
				break;
			}
	}
	if (!left)
		fprintf(o, "  (more in the kernel log: dmesg)\n");
}

// The name the bootloader found the panel by, and what Linux calls it: /lib/starter/panels has "PATTERN COMPATIBLE" lines.
bool panel_find(char *name, size_t n, char *compatible, size_t cn)
{
	char word[200], *p = word;
	struct buf b;
	bool found = false;

	cmdline_word("msm_drm.dsi_display0", word, sizeof word);
	word[strcspn(word, ":")] = 0;
	if (!strncmp(p, "qcom,", 5))
		p += 5;
	snprintf(name, n, "%s", p);
	if (!*p || !read_all(P("/lib/starter/panels"), 4096, &b))
		return false;
	for (char *l = strtok((char *)b.p, "\n"); l && !found; l = strtok(NULL, "\n")) {
		char *sp = strchr(l, ' ');

		if (!sp)
			continue;
		*sp = 0;
		if ((found = !fnmatch(l, p, 0)))
			snprintf(compatible, cn, "%s", sp + 1);
	}
	free(b.p);
	return found;
}

static bool one_loader(const char *dir, void *arg)
{
	const char *why = loader_check(dir);

	fprintf(arg, "  %s: %s\n", strrchr(dir, '/') + 1, why ? why : "passed");
	return false;
}

void report(FILE *o)
{
	char a[256], b[128];
	struct utsname u;
	bool known;

	uname(&u);
	fprintf(o, "OQVR starter report\n\n[system]\n  kernel %s\n  %s\n  board %s\n  up %ld s\n", u.release, u.version,
		read_line(P("/proc/device-tree/model"), a, sizeof a), uptime_s());
	known = panel_find(a, sizeof a, b, sizeof b);
	fprintf(o, "  panel %s: %s\n", *a ? a : "without a name", known ? b : "UNKNOWN");
	fprintf(o, "  download mode %s\n", read_line(P("/sys/module/msm_poweroff/parameters/download_mode"), a, sizeof a));
	fprintf(o, "\n[command line]\n");
	command_line(o);
	fprintf(o, "\n[loader self-check]\n");
	loaders_each(one_loader, o);
	fprintf(o, "\n[devices a start needs]\n");
	needed(o);
	fprintf(o, "\n[display]\n");
	each("/sys/class/drm", drm, o);
	each("/sys/class/backlight", light, o);
	fprintf(o, "\n[supplies that are on]\n");
	each("/sys/class/regulator", rail, o);
	fprintf(o, "\n[power]\n");
	if (!gauge_ok())
		fprintf(o, "  " NO_GAUGE "\n");
	each("/sys/class/power_supply", supply, o);
	fprintf(o, "\n[temperature]\n");
	each("/sys/class/thermal", zone, o);
	each("/sys/class/thermal", cooler, o);
	fprintf(o, "\n[memory translation: groups]\n");
	each("/sys/kernel/iommu_groups", group, o);
	fprintf(o, "\n[partitions]\n");
	each("/sys/class/block", part, o);
	fprintf(o, "\n[devices without a driver]\n");
	list_unbound = true;
	each("/sys/bus/platform/devices", device, o);
	fprintf(o, "\n[devices with a driver]\n");
	list_unbound = false;
	each("/sys/bus/platform/devices", device, o);
	fprintf(o, "\n[kernel log, chosen lines]\n");
	log_lines(o);
	fprintf(o, "\nend of report\n");
}
