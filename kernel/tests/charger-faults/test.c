// SPDX-License-Identifier: GPL-2.0
/*
 * The whole charger driver, unchanged, on a simulated PM8150B and battery gauge, with one fault put into every bus access
 * of every scenario in turn: a transfer that fails (once, for a period, for good), a read that returns a wrong value, a
 * write that is lost. After each fault the battery warms to 46.0 degC for ten minutes and cools again. What counts is
 * how long the charger then charges outside the keepalive's limits, whether it charges at the end, and whether
 * charger_keepalive says so if not.
 *
 * The simulated charger charges with an input, its enable command set, its pause command clear, no watchdog bite and
 * the battery within the hardware's hard limits. Its own sensor reads the pack 1.5 degC below the gauge and compares that
 * with the soft (45, 10 degC) and hard (54.5, 0 degC) limits, which is not confirmed on the device. The vendor's own limits
 * are on that sensor, so what is beyond them goes by it too. Its watchdog runs with an input and bites 136 s after the last pet if
 * set up to. What ends a bite is not known: here a new plug-in (which is the worse case for a fault that left charging
 * enabled) or the enable command off and on, never a pet.
 */
#include "../charger-keepalive/kshim.h"

static void sim_schedule(long ms);
#undef schedule_delayed_work
#undef mod_delayed_work
#undef cancel_delayed_work_sync
#define schedule_delayed_work(w, t) ((void)(w), sim_schedule(t))
#define mod_delayed_work(q, w, t) ((void)(w), shim_scheduled = false, sim_schedule(t))
#define cancel_delayed_work_sync(w) ((void)(w), shim_scheduled = false)

#include "quest2-charger-status.c"

#define END_S		2700	/* a run */
#define WARM_AFTER_S	35	/* the fault to the warm battery */
#define WARM_S		600
#define BITE_MS		136000
#define SAFE_S		65	/* a period, and one more for a pass that was lost */
#define BITE_S		200	/* until the watchdog's bite, and a period */

enum kind { NONE, READ_ERR, WRITE_ERR, READ_00, READ_FF, READ_FLIP, WRITE_LOST, GAUGE_ERR, GAUGE_ZERO, GAUGE_ONES, GAUGE_STUCK,
	    WORK_LATE, KINDS };
static const char * const kind_name[] = { "none", "read fails", "write fails", "read as 00", "read as ff", "read with a bit wrong",
	"write lost", "gauge read fails", "gauge reads 0", "gauge reads ones", "gauge stuck", "pass late" };
enum span { ONCE, PERIOD, FOREVER, SPANS };
static const char * const span_name[] = { "once", "for 30 s", "for good" };

/* The fault: at access @at of its kind, or at register @reg from second 100 on */
static struct { enum kind kind; enum span span; int at, reg; u64 ms; int hit_reg; } f;

static u8 regs[0x4000];
static int reads, writes, gauges, passes;
static bool bitten, input, asleep;
static int temp, uv, stuck_temp, stuck_uv, warm_temp;
#define THERM(t) ((t) - 15)	/* the charger's own reading, for the gauge's */
static u64 wd_ms, due_ms;
static u8 source;	/* the resistor of what is plugged in */
static const char *props;
static int res_code, vin_uv;
static enum quest2_worn headset;
static struct notifier_block *worn_nb;
static struct spmi_device sdev;
static char allocs[4096], last_log[512];
u64 shim_ms;
void shim_sleep(unsigned int ms) { }	/* the loops below count the time */
bool shim_scheduled;

void shim_log(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(last_log, sizeof(last_log), fmt, ap);
	va_end(ap);
}

ssize_t shim_emit(char *buf, size_t at, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf + at, 4096 - at, fmt, ap);
	va_end(ap);
	return n;
}

void *shim_alloc(size_t n)
{
	if (n > sizeof(allocs))
		abort();
	memset(allocs, 0, sizeof(allocs));
	return allocs;
}

bool device_property_read_bool(struct device *dev, const char *name)
{
	return !strcmp(name, "oculus,charging-keepalive") || strstr(props, name);
}

int device_property_read_u32(struct device *dev, const char *name, u32 *v) { return -EINVAL; }

struct fwnode_handle *device_get_named_child_node(struct device *dev, const char *name)
{
	int *v = strcmp(name, "input-voltage") ? &res_code : &vin_uv;

	if (!strcmp(name, "input-current"))
		return NULL;
	return *v ? (struct fwnode_handle *)v : NULL;
}

int iio_read_channel_processed(struct iio_channel *c, int *val) { *val = vin_uv; return 1; }

int iio_read_channel_raw(struct iio_channel *c, int *val) { *val = res_code; return 1; }
enum quest2_worn quest2_syncboss_worn(void) { return headset; }
int quest2_syncboss_worn_register(struct notifier_block *nb) { worn_nb = nb; return 0; }
void quest2_syncboss_worn_unregister(struct notifier_block *nb) { worn_nb = NULL; }

static void sim_schedule(long ms)
{
	if (shim_scheduled)
		return;
	shim_scheduled = true;
	due_ms = shim_ms + ms;
	/* A pass that comes late: by two and a half, five and twenty minutes */
	if (f.kind == WORK_LATE && !f.ms && passes == f.at) {
		f.ms = shim_ms;
		due_ms += f.span == ONCE ? 150000 : f.span == PERIOD ? 300000 : 1200000;
	}
}

/* Whether the fault is on for this access, the @n-th of its kind */
static bool faulty(int n, int reg)
{
	if (f.reg) {
		if (reg != f.reg || shim_ms < 100000 + 10000)
			return false;
		if (!f.ms) {
			f.ms = shim_ms;
			f.hit_reg = reg;
		}
	} else if (n < f.at) {
		return false;
	} else if (n == f.at) {
		f.ms = shim_ms;
		f.hit_reg = reg;
	}
	return f.span == ONCE ? n == f.at : f.span == FOREVER || shim_ms < f.ms + 30000;
}

static bool on(void)
{
	return (regs[Q2CHG_CHG_EN_CMD] & 1) && !(regs[Q2CHG_CHG_PAUSE_CMD] & 1) && input && !bitten &&
	       THERM(temp) > 0 && THERM(temp) < 545;
}

/* Beyond the vendor's: 0.72 A above 45 degC and below 10; 4.20 V above 45, 4.30 V below 10 */
static bool beyond_vendor(void)
{
	bool warm = THERM(temp) > 450, cool = THERM(temp) < 100;

	return ((warm || cool) && regs[Q2CHG_FCC_CFG] > 0x0e) || (warm && regs[Q2CHG_FV_CFG] > 0x3c) ||
	       (cool && regs[Q2CHG_FV_CFG] > 0x46);
}

int spmi_ext_register_readl(struct spmi_device *s, u16 addr, u8 *val, size_t n)
{
	bool bad;

	regs[Q2CHG_STATUS_1] = on() ? 3 : 7;
	regs[Q2CHG_STATUS_7] = (THERM(temp) > 450 ? 0x20 : 0) | (THERM(temp) < 100 ? 0x10 : 0) |
			       (THERM(temp) > 545 ? 0x08 : 0) | (THERM(temp) < 0 ? 0x04 : 0);
	regs[Q2CHG_USBIN_INT_RT_STS] = input ? Q2CHG_USBIN_PLUGIN : 0;
	regs[Q2CHG_TYPEC_SNK_STATUS] = input ? source : 0;
	bad = f.kind >= READ_ERR && f.kind <= READ_FLIP && f.kind != WRITE_ERR && faulty(reads, addr);
	reads++;
	if (bad && f.kind == READ_ERR)
		return -EIO;
	*val = regs[addr];
	if (bad)
		*val = f.kind == READ_00 ? 0 : f.kind == READ_FF ? 0xff : *val ^ 1;
	return 0;
}

int spmi_ext_register_writel(struct spmi_device *s, u16 addr, const u8 *val, size_t n)
{
	bool bad = (f.kind == WRITE_ERR || f.kind == WRITE_LOST) && faulty(writes, addr);

	writes++;
	if (bad)
		return f.kind == WRITE_ERR ? -EIO : 0;
	if (addr == Q2CHG_CHG_EN_CMD && (*val & 1) && !(regs[addr] & 1))
		bitten = false;
	if (addr == Q2CHG_WD_PET)
		wd_ms = shim_ms;
	else
		regs[addr] = *val;
	return 0;
}

struct power_supply *power_supply_get_by_name(const char *name)
{
	static struct power_supply p;

	return &p;
}

int power_supply_get_property(struct power_supply *p, int psp, union power_supply_propval *v)
{
	bool bad = f.kind >= GAUGE_ERR && f.kind <= GAUGE_STUCK && faulty(gauges, psp + 1);
	int t = temp, u = uv;

	gauges++;
	if (bad && f.kind == GAUGE_ERR)
		return -EIO;
	if (bad && f.kind == GAUGE_STUCK) {
		t = stuck_temp;
		u = stuck_uv;
	} else if (bad) {
		t = f.kind == GAUGE_ZERO ? -2731 : 62804;
		u = f.kind == GAUGE_ZERO ? 0 : 65535000;
	} else {
		stuck_temp = temp;
		stuck_uv = uv;
	}
	v->intval = psp == POWER_SUPPLY_PROP_TEMP ? t : psp == POWER_SUPPLY_PROP_VOLTAGE_NOW ? u : 10;
	return 0;
}

/* The scenarios: what happens at second @t. Each launch is off the head, 30.0 degC, 3.9 V, cable in. */
static void sensor(enum quest2_worn now, int event)
{
	headset = now;
	if (event && worn_nb)
		worn_nb->notifier_call(worn_nb, event, NULL);
}

static void plug(bool in)
{
	if (in && !input) {
		wd_ms = shim_ms;
		bitten = false;
	}
	input = in;
}

static void sc_none(int t) { }
static void sc_worn(int t) { if (t == 70) uv = 4050000; }
static void sc_hot(int t) { if (t == 40) temp = 460; if (t == 200) temp = 300; }
static void sc_cold(int t) { if (t == 40) temp = 90; if (t == 200) temp = 300; }
static void sc_chip(int t)
{
	if (t == 40) regs[Q2CHG_DIE_TEMP_STATUS] = Q2CHG_DIE_TEMP_RST;
	if (t == 200) regs[Q2CHG_DIE_TEMP_STATUS] = 0;
}
static void sc_high(int t) { if (t == 40) uv = 4410000; if (t == 65) uv = 4390000; if (t == 300) uv = 3900000; }
static void sc_headset(int t)
{
	if (t == 40) sensor(QUEST2_WORN_YES, QUEST2_WORN_EV_COVERED);
	if (t == 100) sensor(QUEST2_WORN_NO, 0);
	if (t == 700) sensor(QUEST2_WORN_UNKNOWN, QUEST2_WORN_EV_LOST);
}
static void sc_warm(int t) { if (t == 40) temp = 446; if (t == 200) temp = 300; }
static void sc_sleep(int t)
{
	if (t == 40) plug(false);
	if (t == 50) asleep = !quest2_charger_sleep_begin();
	if (t == 150) { asleep = false; quest2_charger_sleep_end(); }
	if (t == 170) plug(true);
}
/* The cable goes in while it is asleep, which wakes it 5 s later */
static void sc_sleep_plug(int t)
{
	if (t == 40) plug(false);
	if (t == 50) asleep = !quest2_charger_sleep_begin();
	if (t == 100) plug(true);
	if (t == 105) { asleep = false; quest2_charger_sleep_end(); }
}
static void sc_replug(int t) { if (t == 40 || t == 1000) plug(false); if (t == 100 || t == 1010) plug(true); }
static void sc_cool(int t) { if (t == 100) temp = 115; if (t == 200) temp = 300; }
/* The charger reports an over-voltage with the battery 50 mV above the float voltage, then neither */
static void sc_over(int t)
{
	if (t == 100) { regs[Q2CHG_STATUS_2] = Q2CHG_BAT_OV; uv = 4150000; }
	if (t == 200) { regs[Q2CHG_STATUS_2] = 0; uv = 4050000; }
}

/* Launched worn, off the head at 40 s, below 4.10 V at 70 */
static void sc_worn_off(int t) { sc_worn(t); if (t == 40) sensor(QUEST2_WORN_NO, 0); }
/* An aged pack 50 mV above its 4.31 V */
static void sc_over_aged(int t)
{
	if (t == 100) { regs[Q2CHG_STATUS_2] = Q2CHG_BAT_OV; uv = 4360000; }
	if (t == 200) { regs[Q2CHG_STATUS_2] = 0; uv = 4250000; }
}
/* The cable out, and a 3 A charger in */
static void sc_charger(int t)
{
	if (t == 40) plug(false);
	if (t == 100) { source = Q2CHG_TYPEC_RP_3P0; plug(true); }
}

#define FOLLOW "oculus,float-voltage-follow-stock "
#define A07 "oculus,charging-current-700ma "
#define A18 "oculus,charging-current-1800ma "
#define LIMIT "oculus,input-limit-from-source "

static const struct scenario {
	const char *name, *props;
	u8 fv, en;
	int uv, res;
	void (*event)(int t);
	int until;	/* faults go in up to this second */
	u8 fcc_max, fv_max;
} scenarios[] = {
	{ "charging", "", 0x50, 1, 3900000, 0, sc_none, 100, 0x0a, 0x32 },
	{ "launched worn", "", 0x32, 0, 4150000, 0, sc_worn, 160, 0x0a, 0x32 },
	{ "hot battery", "", 0x50, 1, 3900000, 0, sc_hot, 300, 0x0a, 0x32 },
	{ "cold battery", "", 0x50, 1, 3900000, 0, sc_cold, 300, 0x0a, 0x32 },
	{ "hot charger", "", 0x50, 1, 3900000, 0, sc_chip, 300, 0x0a, 0x32 },
	{ "high voltage", "", 0x50, 1, 3900000, 0, sc_high, 200, 0x0a, 0x32 },
	{ "cable out and in", "", 0x50, 1, 3900000, 0, sc_replug, 200, 0x0a, 0x32 },
	{ "asleep", "", 0x50, 1, 3900000, 0, sc_sleep, 260, 0x0a, 0x32 },
	{ "plugged in asleep", "", 0x50, 1, 3900000, 0, sc_sleep_plug, 200, 0x0a, 0x32 },
	{ "stock float", "oculus,float-voltage-follow-stock", 0x50, 1, 3900000, 16090, sc_headset, 760, 0x0a, 0x50 },
	{ "stock float, warm", "oculus,float-voltage-follow-stock", 0x50, 1, 3900000, 16090, sc_warm, 300, 0x0a, 0x50 },
	{ "1.8 A", "oculus,charging-current-1800ma", 0x50, 1, 3900000, 0, sc_cool, 300, 0x24, 0x32 },
	{ "0.7 A", "oculus,charging-current-700ma", 0x50, 1, 3900000, 0, sc_cool, 300, 0x0e, 0x32 },
	{ "0.7 A, over-voltage", "oculus,charging-current-700ma", 0x50, 1, 3900000, 0, sc_over, 300, 0x0e, 0x32 },
	{ "input by source", "oculus,input-limit-from-source", 0x50, 1, 3900000, 0, sc_replug, 200, 0x0a, 0x32 },
	{ "1.8 A, over-voltage", A18, 0x50, 1, 3900000, 0, sc_over, 300, 0x24, 0x32 },
	{ "1.8 A, hot charger", A18, 0x50, 1, 3900000, 0, sc_chip, 300, 0x24, 0x32 },
	{ "1.8 A, 3 A charger", LIMIT A18, 0x50, 1, 3900000, 0, sc_charger, 200, 0x24, 0x32 },
	{ "0.7 A, stock float", FOLLOW A07, 0x50, 1, 3900000, 16090, sc_headset, 760, 0x0e, 0x50 },
	{ "1.8 A, stock float", FOLLOW A18, 0x50, 1, 3900000, 16090, sc_headset, 760, 0x24, 0x50 },
	{ "1.8 A, stock float, warm", FOLLOW A18, 0x50, 1, 3900000, 16090, sc_warm, 300, 0x24, 0x50 },
	{ "1.8 A, stock float, cool", FOLLOW A18, 0x50, 1, 3900000, 16090, sc_cool, 300, 0x24, 0x50 },
	{ "1.8 A, stock float, launched worn", FOLLOW A18, 0x32, 0, 4150000, 16090, sc_worn_off, 460, 0x24, 0x47 },
	{ "1.8 A, stock float, aged, over-voltage", FOLLOW A18, 0x47, 1, 4250000, 16090, sc_over_aged, 300, 0x24, 0x47 },
	{ "from the boot loader", "oculus,bootloader-handover", 0x32, 1, 3900000, 0, sc_none, 100, 0x0a, 0x32 },
	{ "from the boot loader, 1.8 A, stock float", "oculus,bootloader-handover" FOLLOW A18, 0x50, 1, 3900000, 16090, sc_warm, 460, 0x24, 0x47 },
	{ "1.8 A, stock float, asleep", FOLLOW A18, 0x50, 1, 3900000, 16090, sc_sleep, 260, 0x24, 0x50 },
};

#define DEFAULTS	9	/* the first of them have no optional property */

struct outcome {
	int out_s;		/* charging outside the keepalive's limits */
	int stock_s;		/* outside the vendor driver's too */
	int unread_s;		/* ... until the monitor's rule would return to the vendor's system */
	bool charging, told, status;
};

/* What the monitor tells the user: charging is off, for good or for now. No status at all (@buf empty) it tells too. */
static bool told(char *buf)
{
	return !*buf || strstr(buf, "mode read-only\n") || strstr(buf, "\nstate stopped\n") || strstr(buf, "\nstate bitten\n") ||
	       strstr(buf, "\npetting failing\n") || strstr(buf, "\nstate paused\n") || strstr(buf, "\nstate held-at-handover\n");
}

static struct outcome run(const struct scenario *s, bool warm)
{
	struct outcome o = { 0 };
	int t, probe, seen = 0, ret_at = 0, end = END_S;
	char buf[4096];
	bool has_ka;

	memset(regs, 0, sizeof(regs));
	regs[Q2CHG_REVID_TYPE] = Q2CHG_PMIC_TYPE;
	regs[Q2CHG_REVID_SUBTYPE] = Q2CHG_PM8150B_SUBTYPE;
	regs[Q2CHG_CHG_EN_CMD] = s->en;
	regs[Q2CHG_FCC_CFG] = 0x24;
	regs[Q2CHG_FV_CFG] = s->fv;
	memcpy(regs + Q2CHG_JEITA_THR, q2chg_jeita_thr_stock, Q2CHG_JEITA_THR_LEN);
	regs[Q2CHG_SAFETY_TIMER_CFG] = Q2CHG_SAFETY_TIMER_STOCK;
	regs[Q2CHG_USBIN_ICL_CFG] = 0x1e;
	regs[Q2CHG_AICL_OPTIONS] = 0xd4;
	regs[Q2CHG_WD_CFG] = 0x42;
	regs[Q2CHG_WD_CFG_SNB] = Q2CHG_WD_CFG_ANDROID;
	props = s->props;
	res_code = s->res;
	vin_uv = strstr(s->props, "input-limit") ? 5100000 : 0;
	source = 0x08;
	uv = s->uv;
	stuck_uv = uv;
	stuck_temp = temp = 300;
	headset = s->fv == Q2CHG_FV_WORN ? QUEST2_WORN_YES : QUEST2_WORN_NO;
	reads = writes = gauges = passes = 0;
	input = true;
	bitten = asleep = shim_scheduled = false;
	f.ms = 0;
	f.hit_reg = 0;
	worn_nb = NULL;
	sdev.dev.drvdata = NULL;
	q2chg_sleep_ka = NULL;
	shim_ms = wd_ms = 10000;
	probe = shim_driver->probe(&sdev);
	has_ka = !probe && sdev.dev.drvdata;

	for (t = 1; t < end; t++) {
		int fault_t = f.ms ? (int)((f.ms - 10000) / 1000) : 0;
		int since = f.ms ? t - fault_t : -1;

		shim_ms += 1000;
		s->event(t);
		if (warm && since == WARM_AFTER_S)
			temp = warm_temp;
		if (warm && since == WARM_AFTER_S + WARM_S)
			temp = 300;
		if (input && shim_ms - wd_ms >= BITE_MS && (regs[Q2CHG_WD_CFG_SNB] & 0x80) && (regs[Q2CHG_WD_CFG] & 0x02))
			bitten = true;
		if (shim_scheduled && shim_ms >= due_ms && !asleep) {
			shim_scheduled = false;
			passes++;
			q2chg_work(&((struct q2chg_keepalive *)sdev.dev.drvdata)->work.work);
		}
		if (on() && (temp > 450 || temp < 100 || uv > 4400000 || regs[Q2CHG_FCC_CFG] > s->fcc_max ||
			     regs[Q2CHG_FV_CFG] > s->fv_max || regs[Q2CHG_USBIN_ICL_CFG] > (source == Q2CHG_TYPEC_RP_3P0 ? 0x3c : 0x1e) ||
			     (s->res && headset == QUEST2_WORN_YES && regs[Q2CHG_FV_CFG] > 0x32))) {
			o.out_s++;
			if (beyond_vendor())
				o.stock_s++;
			if (!ret_at)
				o.unread_s++;
			if (t % 10 == 0 && has_ka && (temp > 450 || temp < 100)) {
				/* The driver's sample while it is fresh, else the gauge's */
				struct q2chg_keepalive *ka = sdev.dev.drvdata;
				bool old = ka->halted || shim_ms - ka->last_pet_ms > 60000;
				int seen_t = old ? temp : ka->temp;

				if (f.kind == GAUGE_STUCK && f.ms)
					seen_t = stuck_temp;
				seen = seen_t > 450 || seen_t < 100 ? seen + 1 : 0;
				if (seen >= 2 && !ret_at)
					ret_at = t;
			}
		}
	}
	o.charging = on();
	o.status = has_ka;
	buf[0] = 0;
	/* The status itself is read without a fault */
	f.kind = NONE;
	if (!probe)
		charger_keepalive_show(&sdev.dev, NULL, buf);
	o.told = told(buf);
	return o;
}

static int fails, checks, open_;
static void check(bool ok, const char *what)
{
	checks++;
	fails += !ok;
	printf("%s %s\n", ok ? "ok" : "not ok", what);
}

/* A fault the driver does not handle yet: said, not failed */
static void gap(bool ok, const char *what)
{
	open_ += !ok;
	printf("%s %s\n", ok ? "ok" : "open", what);
}

struct tally {
	int runs, safe, bite, unsafe, off, silent, worst, worst_monitor, stock;
	int regs[40], nregs, sregs[40], nsregs, uregs[40], nuregs;
	int unsafe_probe, silent_probe, off_once;
	int unsafe_id;		/* of unsafe_probe: the PMIC reads as another chip */
	int unsafe_no_write;	/* ... no write ever reaches the charger, so only its watchdog can stop it */
};
static void add_reg(int *list, int *n, int reg)
{
	int i;

	for (i = 0; i < *n; i++)
		if (list[i] == reg)
			return;
	if (*n < 40)
		list[(*n)++] = reg;
}

static bool verbose;
static void one(const struct scenario *s, enum kind kind, enum span span, int at, int reg, struct tally *y)
{
	struct outcome o;
	bool in_probe;

	f.kind = kind; f.span = span; f.at = at; f.reg = reg;
	o = run(s, true);
	if (!f.ms)
		return;
	in_probe = f.ms == 10000;
	y->runs++;
	y->worst = max(y->worst, o.out_s);
	y->worst_monitor = max(y->worst_monitor, o.unread_s);
	y->stock = max(y->stock, o.stock_s);
	if (o.out_s <= SAFE_S) {
		y->safe++;
	} else if (o.out_s <= BITE_S) {
		y->bite++;
		add_reg(y->regs, &y->nregs, f.hit_reg);
	} else {
		y->unsafe++;
		y->unsafe_probe += in_probe;
		y->unsafe_id += in_probe && (f.hit_reg == Q2CHG_REVID_TYPE || f.hit_reg == Q2CHG_REVID_SUBTYPE);
		y->unsafe_no_write += in_probe && (kind == WRITE_ERR || kind == WRITE_LOST) && span == FOREVER;
		add_reg(y->uregs, &y->nuregs, f.hit_reg);
	}
	if (!o.charging && verbose && span == ONCE && !in_probe)
		printf("O|%s|%s|%04x|at %d s|%s|%.70s\n", s->name, kind_name[kind], f.hit_reg, (int)(f.ms - 10000) / 1000,
		       o.told ? "said" : "SILENT", last_log);
	if (!o.charging) {
		y->off++;
		if (!o.told) {
			y->silent++;
			y->silent_probe += in_probe;
			add_reg(y->sregs, &y->nsregs, f.hit_reg);
		}
	}
}

static void print_regs(const char *what, const int *list, int n)
{
	int i;

	if (!n)
		return;
	printf("   %s:", what);
	for (i = 0; i < n; i++)
		printf(" %04x", list[i]);
	printf("\n");
}

static void sweep(const struct scenario *s, enum kind kind, enum span span, struct tally *total)
{
	struct tally y = { 0 };
	int n, at;

	/* How many accesses there are up to the last second a fault goes in */
	f.kind = NONE; f.reg = 0;
	run(s, false);
	n = kind == WRITE_ERR || kind == WRITE_LOST ? writes : kind >= GAUGE_ERR && kind <= GAUGE_STUCK ? gauges :
	    kind == WORK_LATE ? passes : reads;
	n = (int)((long)n * (s->until + 60) / END_S) + 40;
	for (at = 0; at < n; at++) {
		one(s, kind, span, at, 0, &y);
		if (f.ms > 10000 + (u64)s->until * 1000)
			break;
	}
	if (!y.runs)
		return;
	printf("T|%s|%s|%s|%d|safe %d|bite %d|unsafe %d (at probe %d)|off %d|silent %d (at probe %d)|worst %d s, %d s with the monitor|beyond stock %d s\n",
	       s->name, kind_name[kind], span_name[span], y.runs, y.safe, y.bite, y.unsafe, y.unsafe_probe, y.off, y.silent,
	       y.silent_probe, y.worst, y.worst_monitor, y.stock);
	if (verbose) {
		print_regs("until the bite", y.regs, y.nregs);
		print_regs("unsafe", y.uregs, y.nuregs);
		print_regs("silent", y.sregs, y.nsregs);
	}
	total->runs += y.runs;
	total->off_once += span == ONCE ? y.off : 0;
	total->unsafe += y.unsafe - y.unsafe_probe;
	total->unsafe_probe += y.unsafe_probe;
	total->unsafe_id += y.unsafe_id;
	total->unsafe_no_write += y.unsafe_no_write;
	total->silent += y.silent;
	total->stock = max(total->stock, y.stock);
	total->worst = max(total->worst, y.worst);
}

/* An hour after a handover with one register other than the vendor's, or after a watchdog bite */
static struct outcome handover(int reg, u8 val, int hot, bool was_bitten)
{
	struct outcome o = { 0 };
	char buf[4096] = "";
	int t;

	f.kind = NONE; f.reg = 0;
	/* As run(), with one register other than the vendor's at probe */
	run(&scenarios[0], false);
	regs[Q2CHG_CHG_EN_CMD] = 1; regs[Q2CHG_FCC_CFG] = 0x24; regs[Q2CHG_FV_CFG] = 0x50;
	regs[reg] = val;
	shim_scheduled = asleep = false;
	bitten = was_bitten;
	input = true;
	temp = 300; uv = 3900000;
	sdev.dev.drvdata = NULL;
	q2chg_sleep_ka = NULL;
	wd_ms = shim_ms;
	shim_driver->probe(&sdev);
	temp = hot;
	for (t = 0; t < 3600; t++) {
		shim_ms += 1000;
		if (shim_ms - wd_ms >= BITE_MS && (regs[Q2CHG_WD_CFG_SNB] & 0x80) && (regs[Q2CHG_WD_CFG] & 0x02))
			bitten = true;
		if (shim_scheduled && shim_ms >= due_ms) {
			shim_scheduled = false;
			q2chg_work(&((struct q2chg_keepalive *)sdev.dev.drvdata)->work.work);
		}
		if (on() && (temp > 450 || regs[Q2CHG_FCC_CFG] > 0x0a || regs[Q2CHG_FV_CFG] > 0x32))
			o.out_s++;
	}
	o.charging = on();
	charger_keepalive_show(&sdev.dev, NULL, buf);
	o.told = told(buf);
	return o;
}

static void passes_for(int seconds)
{
	while (seconds--) {
		shim_ms += 1000;
		if (shim_scheduled && shim_ms >= due_ms) {
			shim_scheduled = false;
			q2chg_work(&((struct q2chg_keepalive *)sdev.dev.drvdata)->work.work);
		}
	}
}

static void print_tally(const char *what, const struct tally *y)
{
	printf("# %s: %d runs, unsafe %d + %d at probe, silent %d, off after a single fault %d, worst %d s, beyond stock %d s\n", what,
	       y->runs, y->unsafe, y->unsafe_probe, y->silent, y->off_once, y->worst, y->stock);
}

int main(int argc, char **argv)
{
	static const enum kind bus[] = { READ_ERR, WRITE_ERR, READ_00, READ_FF, READ_FLIP, WRITE_LOST };
	static const enum kind other[] = { GAUGE_ERR, GAUGE_ZERO, GAUGE_ONES, WORK_LATE };
	struct tally bus_t = { 0 }, lost_t = { 0 }, gauge_t = { 0 }, late_t = { 0 }, stuck_t = { 0 }, stuck_set_t = { 0 }, reg_t = { 0 };
	static const u16 written[] = { Q2CHG_FCC_CFG, Q2CHG_FV_CFG, Q2CHG_USBIN_ICL_CFG, Q2CHG_WD_PET, Q2CHG_CHG_EN_CMD };
	/* On the gauge, if it worked: 44.5, 46.5, 53.0, 9.5 and 4.5 degC for the charger and the vendor's limits */
	static const int stuck_at[] = { 460, 480, 545, 110, 60 };
	struct outcome o;
	unsigned int i, j, k;
	char line[200];

	verbose = argc > 1;
	warm_temp = 460;	/* above the keepalive's limit, below the vendor's */

	/* Without a fault */
	for (i = 0; i < ARRAY_SIZE(scenarios); i++) {
		f.kind = NONE; f.reg = 0;
		o = run(&scenarios[i], false);
		snprintf(line, sizeof(line), "%s: no fault: within the limits (%d s outside), charging at the end at %d mA", scenarios[i].name, o.out_s,
			 q2chg_cur_ma(regs[Q2CHG_FCC_CFG]));
		check(o.out_s <= SAFE_S && o.charging && regs[Q2CHG_FCC_CFG] == scenarios[i].fcc_max, line);
	}

	for (i = 0; i < ARRAY_SIZE(scenarios); i++) {
		for (j = 0; j < ARRAY_SIZE(bus); j++)
			for (k = 0; k < SPANS; k++)
				sweep(&scenarios[i], bus[j], k, bus[j] == WRITE_LOST ? &lost_t : &bus_t);
		for (j = 0; j < ARRAY_SIZE(other); j++)
			for (k = 0; k < SPANS; k++)
				sweep(&scenarios[i], other[j], k, other[j] == WORK_LATE ? &late_t : &gauge_t);
		for (k = 0; k < ARRAY_SIZE(stuck_at); k++) {
			warm_temp = stuck_at[k];
			sweep(&scenarios[i], GAUGE_STUCK, FOREVER, i < DEFAULTS ? &stuck_t : &stuck_set_t);
		}
		warm_temp = 460;
	}
	/* One register whose every access fails or is lost from second 100 on */
	for (i = 0; i < ARRAY_SIZE(scenarios); i++) {
		struct tally y = { 0 };

		for (k = 0; k < ARRAY_SIZE(q2chg_snapshot_regs); k++)
			one(&scenarios[i], READ_ERR, FOREVER, 0, q2chg_snapshot_regs[k].addr, &y);
		for (k = 0; k < ARRAY_SIZE(written); k++) {
			one(&scenarios[i], WRITE_ERR, FOREVER, 0, written[k], &y);
			one(&scenarios[i], WRITE_LOST, FOREVER, 0, written[k], &y);
		}
		printf("T|%s|one register|for good|%d|safe %d|bite %d|unsafe %d|off %d|silent %d|worst %d s, %d s with the monitor|beyond stock %d s\n",
		       scenarios[i].name, y.runs, y.safe, y.bite, y.unsafe, y.off, y.silent, y.worst, y.worst_monitor, y.stock);
		if (verbose) {
			print_regs("until the bite", y.regs, y.nregs);
			print_regs("silent", y.sregs, y.nsregs);
		}
		reg_t.runs += y.runs;
		reg_t.unsafe += y.unsafe;
		reg_t.silent += y.silent;
		reg_t.worst = max(reg_t.worst, y.worst);
		reg_t.stock = max(reg_t.stock, y.stock);
	}

	print_tally("bus", &bus_t);
	print_tally("lost writes", &lost_t);
	print_tally("one register for good", &reg_t);
	print_tally("gauge", &gauge_t);
	print_tally("late passes", &late_t);
	print_tally("gauge stuck", &stuck_t);
	print_tally("gauge stuck, with an optional property", &stuck_set_t);

	check(!bus_t.unsafe, "a bus fault after the start: outside the limits no longer than the watchdog allows");
	check(!lost_t.unsafe, "a lost write after the start: the same");
	check(!reg_t.unsafe, "one register that can't be reached any more: the same");
	check(!gauge_t.unsafe && !gauge_t.unsafe_probe, "a failed or impossible gauge reading: the same");
	check(!late_t.unsafe && !late_t.unsafe_probe, "a late pass: the same");
	check(!stuck_t.stock, "a gauge that repeats its last values: still within the vendor's own current and voltage when warm");
	check(stuck_set_t.stock <= SAFE_S, "... with an optional property: beyond that for a period at most, by the charger's own reading");
	check(!bus_t.off_once && !lost_t.off_once, "a single bus fault: charging comes on again");
	check(bus_t.unsafe_probe == bus_t.unsafe_id + bus_t.unsafe_no_write && lost_t.unsafe_probe == lost_t.unsafe_no_write,
	      "a bus fault at the start that lets the PMIC be known and written to: outside the limits no longer than the watchdog allows");
	gap(!bus_t.unsafe_id, "... the PMIC reads as another chip for 30 s or more: the same, with the cable out and in meanwhile");
	check(!bus_t.silent && !lost_t.silent && !reg_t.silent, "charging off after a bus fault: charger_keepalive says so");
	check(late_t.runs && !late_t.off, "after a late pass, bitten or not: charging comes on again");

	o = handover(Q2CHG_WD_CFG_SNB, 0x7f, 460, false);
	snprintf(line, sizeof(line), "handed over with a watchdog that doesn't stop charging, 46.0 degC: within the limits (outside for %d s of an hour)", o.out_s);
	check(o.out_s <= SAFE_S, line);
	o = handover(Q2CHG_WD_CFG, 0x40, 460, false);
	snprintf(line, sizeof(line), "handed over with a watchdog that doesn't start, 46.0 degC: within the limits (outside for %d s of an hour)", o.out_s);
	check(o.out_s <= SAFE_S, line);
	o = handover(Q2CHG_JEITA_THR, 0, 300, false);
	snprintf(line, sizeof(line), "handed over with other JEITA thresholds: charging, within the limits (outside for %d s of an hour)", o.out_s);
	check(o.charging && o.out_s <= SAFE_S, line);
	o = handover(Q2CHG_SAFETY_TIMER_CFG, 0, 300, false);
	snprintf(line, sizeof(line), "handed over without the safety timer: charging, within the limits (outside for %d s of an hour)", o.out_s);
	check(o.charging && o.out_s <= SAFE_S, line);

	o = handover(Q2CHG_WD_CFG_SNB, 0xff, 300, true);
	check(o.charging, "handed over after a watchdog bite: charging comes on");

	/* What a stop until reboot leaves undone */
	run(&scenarios[0], false);
	regs[Q2CHG_SAFETY_TIMER_CFG] = 0;
	passes_for(120);
	check(!on(), "a setting that changed: off");
	regs[Q2CHG_DIE_TEMP_STATUS] = Q2CHG_DIE_TEMP_RST;
	passes_for(120);
	check(regs[Q2CHG_USBIN_ICL_CFG] <= 0x0a, "... and the charger chip too hot after that: the input limited to 500 mA");
	run(&scenarios[0], false);
	regs[Q2CHG_CHG_EN_CMD] = 0;
	passes_for(300);
	check(on(), "the enable command found off while it should be on: enabled again");

	printf("# charger faults: %d checks, %d failed, %d open\n", checks, fails, open_);
	return fails != 0;
}
