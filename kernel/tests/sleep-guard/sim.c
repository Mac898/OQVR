// SPDX-License-Identifier: GPL-2.0
/* The KUnit cases, then the driver itself (quest2-sleep-guard.c, unchanged) through whole suspends on a simulated
 * headset: random faults at every step, and after each step what must never happen. */
#include "kshim.h"
#include "linux/quest2-sleep.h"

unsigned long kshim_checks;
extern struct kunit_suite *kshim_suite;
extern struct platform_driver *sim_driver;
extern int (*sim_early_init)(void);
int pm_suspend_target_state;
unsigned int freeze_timeout_msecs = 20000;

static struct {
	s64 mono_ms, boot_ms;		/* the two clocks */
	bool alarm_on;
	time64_t alarm_s;		/* the RTC's alarm register */
	struct rtc_timer *timer;
	bool charging, input, held;	/* held: the keepalive's checks are frozen */
	int temp, uv, cap;
	bool gauge_ok;
	/* faults */
	bool alarm_dead, alarm_lies, set_fails, charger_fails, clock_runs;
	int slow_ms;	/* the way back, after the first step */
} hw;
static struct kunit t = { .name = "simulation" };
static struct notifier_block *nb;
static char lastlog[300];
#define CHECK(c) KSHIM_CHECK(&t, c, "(boot %lld ms, last log: %s)", (long long)hw.boot_ms, lastlog)

void sim_log(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(lastlog, sizeof(lastlog), fmt, ap);
	va_end(ap);
}

void mutex_lock(struct mutex *m) { CHECK(!m->held); m->held = 1; }
void mutex_unlock(struct mutex *m) { CHECK(m->held); m->held = 0; }
bool mutex_trylock(struct mutex *m) { return m->held ? false : (m->held = 1); }

/* Awake time: both clocks, and the alarm's interrupt */
static void run_ms(s64 ms)
{
	hw.mono_ms += ms;
	hw.boot_ms += ms;
	if (hw.alarm_on && !hw.alarm_dead && hw.boot_ms / 1000 >= hw.alarm_s) {
		hw.alarm_on = false;
		if (hw.timer)
			hw.timer->func(NULL);
		hw.timer = NULL;
	}
}
long wait_for_completion_timeout(struct completion *c, long ms)
{
	for (; ms > 0 && !c->done; ms -= 100)
		run_ms(100);
	return c->done;
}
ktime_t ktime_get(void) { return hw.mono_ms * 1000000; }
ktime_t ktime_get_boottime(void) { return hw.boot_ms * 1000000; }

static struct device_node rtc_node;
static struct device rtc_dev = { &rtc_node };
static int read_alarm(struct device *d, struct rtc_wkalrm *a)
{
	a->enabled = hw.alarm_on && !hw.alarm_lies;
	a->time.t = hw.alarm_s;
	return 0;
}
static const struct rtc_class_ops ops = { read_alarm };
static struct rtc_device rtc = { .dev = { &rtc_dev }, .ops = &ops };
struct rtc_device *rtc_class_open(const char *name) { return &rtc; }
struct device_node *of_parse_phandle(struct device_node *np, const char *name, int i) { return &rtc_node; }
bool device_may_wakeup(struct device *dev) { return dev == &rtc_dev; }
int rtc_read_time(struct rtc_device *r, struct rtc_time *tm) { tm->t = hw.boot_ms / 1000; return 0; }
void rtc_timer_init(struct rtc_timer *tm, void (*f)(struct rtc_device *), struct rtc_device *r) { tm->func = f; }
int rtc_timer_start(struct rtc_device *r, struct rtc_timer *tm, ktime_t expires, ktime_t period)
{
	if (hw.set_fails)
		return -EIO;
	hw.alarm_s = expires / 1000000000;
	hw.alarm_on = true;
	hw.timer = tm;
	return 0;
}
void rtc_timer_cancel(struct rtc_device *r, struct rtc_timer *tm) { hw.alarm_on = false; hw.timer = NULL; }

static struct power_supply gauge;
struct power_supply *power_supply_get_by_name(const char *name) { return &gauge; }
int power_supply_get_property(struct power_supply *p, int prop, union power_supply_propval *v)
{
	v->intval = prop == POWER_SUPPLY_PROP_TEMP ? hw.temp : prop == POWER_SUPPLY_PROP_CAPACITY ? hw.cap : hw.uv;
	return hw.gauge_ok ? 0 : -EIO;
}

static int s2idle_state(void) { return 0; }
static struct cpuidle_device cpus[NR_CPUS];
struct cpuidle_device *cpuidle_devices[NR_CPUS];
static struct cpuidle_driver drv = { .state_count = 2, .states = { [1] = { s2idle_state } } };
struct cpuidle_driver *cpuidle_get_cpu_driver(struct cpuidle_device *dev) { return dev ? &drv : NULL; }

int quest2_charger_sleep_begin(void)
{
	if (hw.input)
		return -EBUSY;
	if (hw.charger_fails)
		return -EIO;
	hw.held = true;
	hw.charging = false;
	return 0;
}
void quest2_charger_sleep_end(void) { CHECK(hw.held); hw.held = false; hw.charging = true; }

int sysfs_emit(char *buf, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, 4096, fmt, ap);
	va_end(ap);
	return n;
}
int register_pm_notifier(struct notifier_block *n) { nb = n; return 0; }

static struct platform_device pdev;
static struct device_attribute *attr(const char *name)
{
	struct attribute **a;

	for (a = sim_driver->driver.dev_groups; *a; a++)
		if (!strcmp((*a)->name, name))
			return (struct device_attribute *)*a;
	abort();
}
static int store(const char *name, const char *val)
{
	return attr(name)->store(&pdev.dev, attr(name), val, strlen(val));
}
static long status(const char *name)
{
	char buf[4096], *p;

	attr("status")->show(&pdev.dev, attr("status"), buf);
	p = strstr(buf, name);
	return p ? atol(p + strlen(name)) : -1;
}

/* What holds whenever userspace and the keepalive run */
static void check_awake(void)
{
	int c;

	CHECK(!hw.held);
	CHECK(hw.charging);
	CHECK(!hw.alarm_on);
	CHECK(freeze_timeout_msecs == 20000);
	for (c = 0; c < NR_CPUS; c++)
		CHECK(cpus[c].states_usage[1].disable == (c == 7));
}

#define WDT_S 30
/*
 * One write of "freeze" (or "mem") to the kernel's suspend file, as the suspend core goes through it. @spare_ms: how
 * long freezing and the drivers take. @key_ms: a key press that long into the sleep, 0 none. Returns the time
 * nothing was watching, or -1 if the suspend was refused.
 */
static s64 suspend(int state, s64 spare_ms, s64 key_ms)
{
	s64 from = hw.boot_ms, asleep, wake;
	enum quest2_sleep_wdt w;
	int c;

	if (nb->notifier_call(nb, PM_SUSPEND_PREPARE, NULL)) {
		/* The refusing notifier is not called again */
		check_awake();
		return -1;
	}
	/* Half the watchdog's time may be gone: a freezer that gives up still beats it */
	CHECK(WDT_S * 500 + 3 * freeze_timeout_msecs < WDT_S * 1000);
	pm_suspend_target_state = state;
	run_ms(spare_ms);
	w = quest2_sleep_watchdog(WDT_S, true);
	CHECK(w != QUEST2_SLEEP_WDT_REFUSE);
	if (sim_driver->driver.pm->suspend_noirq(&pdev.dev)) {
		nb->notifier_call(nb, PM_POST_SUSPEND, NULL);
		pm_suspend_target_state = PM_SUSPEND_ON;
		check_awake();
		return -1;
	}

	/* Asleep: what has to hold for as long as nothing runs */
	CHECK(state == PM_SUSPEND_TO_IDLE);
	CHECK(!hw.charging && !hw.input);
	CHECK(hw.alarm_on && hw.alarm_s * 1000 > hw.boot_ms + 1000);
	CHECK(hw.alarm_s * 1000 <= from + 120000 + 1000);
	CHECK(hw.temp <= 450 && hw.uv >= 3600000 && hw.cap >= 12);
	for (c = 0; c < NR_CPUS; c++)
		CHECK(!cpus[c].states_usage[1].disable);

	wake = hw.alarm_dead ? LLONG_MAX : hw.alarm_s * 1000;
	if (key_ms && hw.boot_ms + key_ms < wake)
		wake = hw.boot_ms + key_ms;
	/* The running watchdog's reset ends it whatever else fails */
	if (w == QUEST2_SLEEP_WDT_KEEP && wake > hw.boot_ms + WDT_S * 1000) {
		pm_suspend_target_state = PM_SUSPEND_ON;
		return -2;
	}
	CHECK(wake != LLONG_MAX);
	asleep = wake - hw.boot_ms;
	hw.boot_ms = wake;
	if (hw.clock_runs)
		hw.mono_ms += asleep;
	sim_driver->driver.pm->resume_noirq(&pdev.dev);
	CHECK(quest2_sleep_watchdog(WDT_S, true) == w);
	run_ms(300 + hw.slow_ms);
	pm_suspend_target_state = PM_SUSPEND_ON;
	nb->notifier_call(nb, PM_POST_SUSPEND, NULL);
	check_awake();
	return hw.boot_ms - from;
}

static void reset_hw(void)
{
	hw.temp = 300;
	hw.uv = 3900000;
	hw.cap = 60;
	hw.gauge_ok = true;
	hw.input = hw.alarm_dead = hw.alarm_lies = hw.set_fails = hw.charger_fails = hw.clock_runs = false;
	hw.slow_ms = 0;
}

static void simulate(unsigned int seed)
{
	long i, done = 0, refused = 0;
	s64 r, worst = 0;
	int c;

	hw.mono_ms = hw.boot_ms = 40000;
	hw.charging = true;
	for (c = 0; c < NR_CPUS; c++) {
		cpus[c].enabled = 1;
		cpus[c].states_usage[1].disable = c == 7;
		cpuidle_devices[c] = &cpus[c];
	}
	reset_hw();
	sim_early_init();

	/* Before the device exists, and after boot: refused */
	CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) == -1);
	CHECK(sim_driver->probe(&pdev) == 0);
	CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) == -1);
	CHECK(store("request", "20") == -EPERM);
	store("enable", "1");
	store("request", "20");
	CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) == -1);	/* the alarm not tested */
	hw.alarm_dead = true;
	CHECK(store("test", "1") == -ETIMEDOUT);
	store("request", "20");
	CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) == -1);
	hw.alarm_dead = false;
	CHECK(store("test", "1") > 0);

	/* Without a request, and twice on one */
	CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) == -1);
	CHECK(store("request", "20") > 0);
	CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) > 0);
	CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) == -1);
	CHECK(status("alarm_failed ") == 0);
	/* Not a system suspend, and not too long */
	store("request", "20");
	CHECK(suspend(PM_SUSPEND_MEM, 200, 0) == -1);
	CHECK(store("request", "21") == -ERANGE);
	store("enable_long", "1");
	CHECK(store("request", "120") == -ERANGE);

	/* Random requests, delays, keys and faults that leave the alarm good */
	srand(seed);
	for (i = 0; i < 200000; i++) {
		char s[16];

		reset_hw();
		hw.input = rand() % 20 == 0;
		hw.set_fails = rand() % 50 == 0;
		hw.alarm_lies = rand() % 50 == 0;
		hw.charger_fails = rand() % 50 == 0;
		hw.gauge_ok = rand() % 50 != 0;
		hw.temp = 200 + rand() % 300;
		hw.uv = 3500000 + rand() % 900000;
		hw.cap = 9 + rand() % 90;
		snprintf(s, sizeof(s), "%d", rand() % 130);
		store("request", s);
		run_ms(rand() % 7000);
		r = suspend(rand() % 30 ? PM_SUSPEND_TO_IDLE : PM_SUSPEND_MEM, rand() % 20 ? 200 : rand() % 30000,
			    rand() % 4 ? 0 : 1 + rand() % 20000);
		CHECK(r != -2);
		if (r > 0)
			done++;
		else
			refused++;
		if (r > worst)
			worst = r;
		run_ms(rand() % 3000);
	}
	CHECK(status("alarm_failed ") == 0);
	CHECK(done > 1000);
	CHECK(worst <= 123000);

	/* The second switch needs its alarms: they are there now */
	reset_hw();
	CHECK(status("max_s ") == 120);
	store("enable_long", "0");
	CHECK(store("request", "120") == -ERANGE);

	/* The alarm dies: with the watchdog, a reset ends it */
	hw.alarm_dead = true;
	store("request", "20");
	CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) == -2);
	hw.boot_ms += 1;
	printf("# simulation: %ld suspends, %ld refused, at most %lld ms with nothing watching, %lu checks\n", done,
	       refused, (long long)worst, kshim_checks);
}

/*
 * From here on in a new process each: a fault that ends every further suspend (0: the alarm, 1: the clock), or a slow
 * way back, which only ends the long ones until the alarm has proven itself again (2).
 */
static void latch(int which)
{
	int c;

	hw.mono_ms = hw.boot_ms = 40000;
	hw.charging = true;
	for (c = 0; c < NR_CPUS; c++) {
		cpus[c].enabled = 1;
		cpus[c].states_usage[1].disable = c == 7;
		cpuidle_devices[c] = &cpus[c];
	}
	reset_hw();
	sim_early_init();
	sim_driver->probe(&pdev);
	store("enable", "1");
	store("enable_long", "1");
	store("test", "1");
	for (c = 0; c < 50; c++) {
		store("request", "10");
		CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) > 0);
	}
	store("request", "120");
	if (which == 2) {
		hw.slow_ms = 9000;
		CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) > 128000);
		CHECK(status("alarm_failed ") == 0);
		CHECK(status("late ") == 1);
		CHECK(status("max_s ") == 20);
		CHECK(store("request", "120") == -ERANGE);
		store("request", "20");
		CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) > 28000);
		CHECK(status("late ") == 2);
		reset_hw();
		for (c = 0; c < 50; c++) {
			CHECK(status("max_s ") == 20);
			store("request", "10");
			CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) > 0);
		}
		CHECK(status("max_s ") == 120);
		return;
	}
	if (which)
		hw.clock_runs = true;
	else
		hw.alarm_dead = true;
	/* Only the key ends a long one whose alarm doesn't come: once */
	CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, which ? 0 : 3600000) > 0);
	CHECK(status("alarm_failed ") == 1);
	reset_hw();
	store("request", "10");
	CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) == -1);
	store("test", "1");
	store("request", "10");
	CHECK(suspend(PM_SUSPEND_TO_IDLE, 200, 0) == -1);
}

int main(int argc, char **argv)
{
	struct kunit_case *c;
	int fails = 0, n = 0;

	if (argc > 1 && !strcmp(argv[1], "latch")) {
		latch(atoi(argv[2]));
		printf("%s latch %s\n", t.failed ? "not ok" : "ok", argv[2]);
		return t.failed;
	}
	for (c = kshim_suite->test_cases; c->run; c++, n++) {
		struct kunit k = { .name = c->name };

		c->run(&k);
		printf("%s %s\n", k.failed ? "not ok" : "ok", c->name);
		fails += k.failed;
	}
	simulate(argc > 1 ? atoi(argv[1]) : 1);
	printf("%s simulation\n", t.failed ? "not ok" : "ok");
	return fails || t.failed;
}
