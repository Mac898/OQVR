// SPDX-License-Identifier: GPL-3.0-or-later
#include "starter.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <unistd.h>

#define GAUGE "/sys/class/power_supply/bq27z561-0"      // the pack's own gauge, which Linux reads too

void battery_read(struct battery *b)
{
	long pct, uv, t, ua = 0;

	*b = (struct battery){ 0 };
	b->ok = read_num(P(GAUGE "/capacity"), &pct) && read_num(P(GAUGE "/voltage_now"), &uv) &&
		read_num(P(GAUGE "/temp"), &t);
	read_num(P(GAUGE "/current_now"), &ua);
	if (b->ok)
		b->percent = pct, b->millivolt = uv / 1000, b->milliamp = ua / 1000, b->decicelsius = t;
}

bool gauge_ok(void)
{
	struct battery b;

	battery_read(&b);
	return b.ok;
}

#define FAN_MAX "7000"          // max-rpm in hollywood-fan.dtsi

static int fan_find(void)
{
	char name[32];

	for (int i = 0; i < 32; i++)
		if (!strcmp(read_line(P("/sys/class/hwmon/hwmon%d/name", i), name, sizeof name), "pwmfan"))
			return i;
	return -1;
}

// With the display off Android's fan driver holds the fan at `silent_rpm` at most, which is 0 unless the device tree has it
// (pwm-tach-fan.c). At the fan's highest speed it limits nothing, and the kernel's own temperature zones drive the fan. The driver
// looks at it at a zone's next change: written after the display went off, the fan stays quiet until something gets hot.
void fan_keep(void)
{
	int i = fan_find();

	if (i < 0)
		say("no fan to keep available");
	else
		put(P("/sys/class/hwmon/hwmon%d/silent_rpm", i), FAN_MAX);
}

// The temperature zones never start the fan for a hot battery alone, so the starter does: at the driver's highest speed, which is
// never less than a zone asks for. A zone that changes its mind sets its own speed: on is said again and again. Off gives the fan
// back: what the zones ask for above their lowest state (4, which they hold always), or quiet.
void fan_run(bool on)
{
	int i = fan_find();
	char s[32] = "0";
	long state;

	if (i < 0)
		return;
	for (int c = 0; !on && c < 64; c++)
		if (!strncmp(read_line(P("/sys/class/thermal/cooling_device%d/type", c), s, sizeof s), "pwm-tach-fan", 12)) {
			bool ok = read_num(P("/sys/class/thermal/cooling_device%d/cur_state", c), &state);

			snprintf(s, sizeof s, "%d", ok && state > 4 ? (state > 7 ? 7 : (int)state) * 1000 : 0);
			break;
		} else {
			strcpy(s, "0");
		}
	put(P("/sys/class/hwmon/hwmon%d/rpm", i), on ? FAN_MAX : s);
}

// Whether a supply other than the battery says it is there; `unknown` when none says anything.
bool charger_present(bool unknown)
{
	DIR *d = opendir(P("/sys/class/power_supply"));
	struct dirent *e;
	bool known = false, on = false;
	long v;

	while (d && (e = readdir(d)))
		if (e->d_name[0] != '.' && read_num(P("/sys/class/power_supply/%s/online", e->d_name), &v))
			known = true, on |= v > 0;
	if (d)
		closedir(d);
	return known ? on : unknown;
}

static void end(int how, const char *what, const char *why)
{
	say("%s: %s", what, why);
#ifdef STARTER_TEST
	if (getenv("STARTER_ROOT")) {
		printf("END %s: %s\n", what, why);
		exit(0);
	}
#endif
	sync();
	usleep(200000);
	reboot(how);            // no reason is stored: the bootloader then goes by `misc` alone
	say("%s failed: hold the power key", what);
	for (;;)
		pause();
}

void power_off(const char *why) { end(RB_POWER_OFF, "power off", why); }
void restart(const char *why) { end(RB_AUTOBOOT, "restart", why); }
