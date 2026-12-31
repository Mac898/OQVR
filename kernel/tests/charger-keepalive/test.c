// SPDX-License-Identifier: GPL-2.0
/*
 * The whole charger driver, unchanged, on a simulated PM8150B and battery gauge: every stop, pause and resume of the
 * keepalive as the register writes it ends in. The simulated charger charges while its enable command is set and its
 * watchdog (bite 136 s after the last pet) has not bitten; a bite lasts until charging is disabled and enabled again. The
 * proximity sensor, the pack resistor and the device tree properties are the test's to set.
 */
#include "quest2-charger-status.c"

static u8 regs[0x4000];
static int fail_read, fail_write;	/* a register whose access fails, 0: none */
static int fail_writes;			/* only so many such writes, 0: all */
static bool pets_lost;			/* the charger takes a pet's write, its watchdog doesn't */
static int fail_reads;			/* only so many such reads, 0: all */
static int bend_addr;			/* a register that takes bend_to when bend_from is written */
static u8 bend_from, bend_to;
static bool full;			/* the charger considers the battery full */
static u8 writes[0x4000];		/* per register, up to 255 */
static int restarts;			/* charging enabled again right after it was disabled, in one pass */
static const char *props;		/* the device tree properties set, besides the keepalive's */
static int pack_age;			/* < 0: no property */
static int res_code;			/* the pack resistor's ADC code, 0: no node, < 0: the read fails */
static int iin_uv;			/* the input current as the ADC has it, 0.2 V/A; 0, < 0: as vin_uv */
static int vin_uv;			/* the input voltage, 0: no node, < 0: the read fails */
static enum quest2_worn headset;
static struct notifier_block *worn_nb;
static bool cover_midway;		/* the sensor is covered after a pass has looked at it */
static int temp, uv, gauge_err;
static bool gauge_missing;
static u64 last_pet;
static char logbuf[65536];
static char allocs[4096];
static int fails, checks;
u64 shim_ms;
bool shim_scheduled;
static struct spmi_device sdev;

void shim_log(const char *fmt, ...)
{
	size_t n = strlen(logbuf);
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(logbuf + n, sizeof(logbuf) - n, fmt, ap);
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

int device_property_read_u32(struct device *dev, const char *name, u32 *v)
{
	if (pack_age < 0)
		return -EINVAL;
	*v = pack_age;
	return 0;
}

struct fwnode_handle *device_get_named_child_node(struct device *dev, const char *name)
{
	int *v = !strcmp(name, "input-voltage") ? &vin_uv : !strcmp(name, "input-current") ? &iin_uv : &res_code;

	return *v ? (struct fwnode_handle *)v : NULL;
}

int iio_read_channel_processed(struct iio_channel *c, int *val)
{
	*val = *(int *)c;
	return *val < 0 ? -EIO : 1;
}

int iio_read_channel_raw(struct iio_channel *c, int *val)
{
	*val = res_code;
	return res_code < 0 ? -EIO : 1;
}

enum quest2_worn quest2_syncboss_worn(void) { return headset; }
int quest2_syncboss_worn_register(struct notifier_block *nb) { worn_nb = nb; return 0; }
void quest2_syncboss_worn_unregister(struct notifier_block *nb) { worn_nb = NULL; }

static bool bite;
static bool bitten(void) { return bite |= shim_ms - last_pet > 136000; }
/* A plug-in: the charger reads disabled until it has settled, as it does with nothing plugged in */
static u64 plug_ms, settle_ms;
static bool settling(void) { return shim_ms - plug_ms < settle_ms; }
static bool fail_in_sleep;	/* the next read after a sleep fails */
void shim_sleep(unsigned int ms)
{
	shim_ms += ms;
	if (fail_in_sleep) {
		fail_in_sleep = false;
		fail_read = Q2CHG_STATUS_1;
		fail_reads = Q2CHG_TRIES;
	}
}

static bool charging(void) { return (regs[Q2CHG_CHG_EN_CMD] & 1) && !bitten(); }

int spmi_ext_register_readl(struct spmi_device *s, u16 addr, u8 *val, size_t n)
{
	if (addr == fail_read) {
		if (fail_reads && !--fail_reads)
			fail_read = 0;
		return -EIO;
	}
	regs[Q2CHG_STATUS_1] = !charging() || settling() || !(regs[Q2CHG_USBIN_INT_RT_STS] & Q2CHG_USBIN_PLUGIN) ? 7 : full ? 5 : 3;
	*val = regs[addr];
	return 0;
}

int spmi_ext_register_writel(struct spmi_device *s, u16 addr, const u8 *val, size_t n)
{
	writes[addr] += writes[addr] < 255;
	if (addr == fail_write) {
		if (fail_writes && !--fail_writes)
			fail_write = 0;
		return -EIO;
	}
	bitten();
	if (addr == Q2CHG_CHG_EN_CMD && (*val & 1) && !(regs[addr] & 1)) {
		restarts++;
		bite = false;
	}
	regs[addr] = addr == bend_addr && *val == bend_from ? bend_to : *val;
	if (addr == Q2CHG_WD_PET && !pets_lost)
		last_pet = shim_ms;
	return 0;
}

struct power_supply *power_supply_get_by_name(const char *name)
{
	static struct power_supply p;

	return gauge_missing ? NULL : &p;
}

int power_supply_get_property(struct power_supply *p, int psp, union power_supply_propval *v)
{
	if (gauge_err)
		return gauge_err;
	if (psp == POWER_SUPPLY_PROP_CYCLE_COUNT && cover_midway) {
		cover_midway = false;
		headset = QUEST2_WORN_YES;
		worn_nb->notifier_call(worn_nb, QUEST2_WORN_EV_COVERED, NULL);
	}
	v->intval = psp == POWER_SUPPLY_PROP_TEMP ? temp : psp == POWER_SUPPLY_PROP_VOLTAGE_NOW ? uv : 10;
	return 0;
}

static void check(bool ok, const char *what)
{
	checks++;
	fails += !ok;
	printf("%s %s\n", ok ? "ok" : "not ok", what);
	if (!ok)
		printf("  %s\n", logbuf + (strlen(logbuf) > 900 ? strlen(logbuf) - 900 : 0));
}

static struct q2chg_keepalive *ka(void) { return sdev.dev.drvdata; }

/* The next launch's; start() without them has none */
static u8 hand_fv, hand_en;
static int hand_uv;
static int hand_reg, hand_val;		/* another register of the handover */
static int hand_fail_read, hand_fail_writes;
static bool hand_bitten;
static bool hand_no_gauge;
static int launch_setup, launch_icl;	/* the vendor's one-time setup: 0: zeros, 2: every bit wrong, 3: as it sets it */
static void defaults(void)
{
	props = "";
	pack_age = -1;
	hand_fail_writes = 0;
	res_code = vin_uv = iin_uv = 0;
	headset = QUEST2_WORN_UNKNOWN;
	hand_fv = Q2CHG_FV_NOT_WORN;
	hand_en = 1;
	hand_uv = 3900000;
	hand_reg = hand_fail_read = 0;
	hand_no_gauge = hand_bitten = false;
}

/* A launch, 30.0 degC, by defaults() with the headset on the table (4.40 V handover), charging, 3.9 V.
 * Writing the register bad_write fails, or with bend it takes 0x33 for 0x32. */
static int launch_with(int bad_write, bool bend)
{
	memset(regs, 0, sizeof(regs));
	memset(writes, 0, sizeof(writes));
	regs[Q2CHG_REVID_TYPE] = Q2CHG_PMIC_TYPE;
	regs[Q2CHG_REVID_SUBTYPE] = Q2CHG_PM8150B_SUBTYPE;
	regs[Q2CHG_CHG_EN_CMD] = hand_en;
	regs[Q2CHG_FCC_CFG] = 0x24;
	regs[Q2CHG_FV_CFG] = hand_fv;
	memcpy(regs + Q2CHG_JEITA_THR, q2chg_jeita_thr_stock, Q2CHG_JEITA_THR_LEN);
	regs[Q2CHG_SAFETY_TIMER_CFG] = Q2CHG_SAFETY_TIMER_STOCK;
	regs[Q2CHG_USBIN_INT_RT_STS] = Q2CHG_USBIN_PLUGIN;
	regs[Q2CHG_USBIN_ICL_CFG] = 0x1e;
	regs[Q2CHG_WD_CFG] = 0x42;
	regs[Q2CHG_WD_CFG_SNB] = Q2CHG_WD_CFG_ANDROID;
	for (unsigned int i = 0; launch_setup && i < ARRAY_SIZE(q2chg_setup_stock); i++)
		regs[q2chg_setup_stock[i].addr] = launch_setup == 3 ? q2chg_setup_stock[i].val : ~q2chg_setup_stock[i].val;
	if (launch_setup == 2)
		regs[Q2CHG_USBIN_ICL_CFG] = launch_icl;
	fail_write = fail_reads = gauge_err = bend_addr = restarts = 0;
	fail_writes = hand_fail_writes;
	pets_lost = false;
	bite = hand_bitten;
	fail_read = hand_fail_read;
	if (hand_reg)
		regs[hand_reg] = hand_val;
	if (bend) {
		bend_addr = bad_write; bend_from = 0x32; bend_to = 0x33;
	} else {
		fail_write = bad_write;
	}
	gauge_missing = hand_no_gauge;
	full = cover_midway = false;
	temp = 300;
	uv = hand_uv;
	shim_ms = last_pet = 10000;
	plug_ms = settle_ms = 0;
	fail_in_sleep = false;
	shim_scheduled = false;
	logbuf[0] = 0;
	sdev.dev.drvdata = NULL;
	worn_nb = NULL;
	return shim_driver->probe(&sdev);
}

static int launch(void) { return launch_with(0, false); }

static int start(void)
{
	defaults();
	return launch();
}

/* The same with the float voltage following the vendor's, a good pack resistor and the headset off the head */
static void start_follow(void)
{
	defaults();
	props = "oculus,float-voltage-follow-stock";
	res_code = 16090;	/* 125.6 kOhm */
	headset = QUEST2_WORN_NO;
	launch();
}

/* Launched worn: 4.10 V, and charging disabled above 4.1 V */
static void worn_launch(int at_uv)
{
	hand_fv = Q2CHG_FV_WORN;
	hand_en = 0;
	hand_uv = at_uv;
	headset = QUEST2_WORN_YES;
	launch();
}

/* n periods; a period runs only if the last one scheduled it */
static void run(int n)
{
	while (n--) {
		shim_ms += 30000;
		if (shim_scheduled) {
			shim_scheduled = false;
			q2chg_work(&ka()->work.work);
		}
	}
}

static void one_pass(void)
{
	if (shim_scheduled) {
		shim_scheduled = false;
		q2chg_work(&ka()->work.work);
	}
}

/* The sensor reports: the pass that follows at once, if any */
static void sensor(enum quest2_worn now, int event)
{
	headset = now;
	if (event && worn_nb)
		worn_nb->notifier_call(worn_nb, event, NULL);
	shim_ms += 1000;
	one_pass();
}

static bool said(const char *s) { return strstr(logbuf, s); }
static int fv(void) { return regs[Q2CHG_FV_CFG]; }

/* charger_keepalive has this whole line */
static bool status(const char *line)
{
	char buf[4096], want[256];

	charger_keepalive_show(&sdev.dev, NULL, buf);
	snprintf(want, sizeof(want), "\n%s\n", line);
	return strstr(buf, want);
}

static void test_handed_over_disabled(void)
{
	static const char follow[] = "oculus,float-voltage-follow-stock";

	defaults(); worn_launch(4150000); run(10);
	check(!charging() && !bitten() && status("state held-at-handover") && !status("stop_reason none"),
	      "launched worn at 4.15 V, charging disabled: stays off above 4.10 V, and the status says so");
	uv = 4100000; run(2);
	check(!charging(), "... not at 4.10 V either");
	uv = 4050000; run(1);
	check(charging() && fv() == 0x32 && regs[Q2CHG_FCC_CFG] == 0x0a && status("state charging"),
	      "... at 4.05 V: on, up to 4.10 V at 0.5 A");
	uv = 4090000; run(20);
	check(charging() && restarts == 1, "... once");
	defaults(); worn_launch(4150000); uv = 4050000; temp = 460; run(3);
	check(!charging(), "... but not at 46.0 degC");
	temp = 300; run(3);
	check(charging(), "... on once it is cool");
	defaults(); worn_launch(4150000); fail_write = Q2CHG_WD_PET; run(1); uv = 4050000; run(1);
	check(!charging(), "... and not with the watchdog not fed");
	defaults(); worn_launch(4150000); gauge_err = -EIO; run(1); gauge_err = 0; uv = 4050000; run(3);
	check(charging(), "... also after a failed gauge read");

	/* Why it was off doesn't matter, only this driver's own limits */
	defaults(); worn_launch(3950000); run(1);
	check(charging() && fv() == 0x32 && status("state charging"), "disabled at 3.95 V: on, whatever the reason was");
	defaults(); hand_en = 0; hand_uv = 4150000; launch(); run(10);
	check(!charging() && status("state held-at-handover"), "disabled with the headset off the head, 4.15 V: waits like that too");
	uv = 4050000; run(1);
	check(charging() && fv() == 0x32, "... and comes on below 4.10 V");
	defaults(); worn_launch(3950000); gauge_err = -EIO; run(3); gauge_err = 0; run(10);
	check(!charging() && ka()->state == Q2CHG_STOPPED, "disabled, then three failed gauge reads: off until reboot");
	defaults(); hand_fv = 0x51; hand_en = 0; launch(); run(5);
	check(ka() && charging() && fv() == 0x32, "disabled at another float voltage: 4.10 V, and on");

	/* The float voltage following the vendor's: a worn headset charges as without it */
	defaults(); props = follow; res_code = 16090; worn_launch(4150000); run(10);
	check(!charging() && fv() == 0x32, "with the vendor's float voltage, launched worn at 4.15 V: off above 4.10 V");
	uv = 4050000; run(1);
	check(charging() && fv() == 0x32 && regs[Q2CHG_FCC_CFG] == 0x0a, "... at 4.05 V, never taken off: on, up to 4.10 V at 0.5 A");
	uv = 4090000; run(100);
	check(charging() && fv() == 0x32 && restarts == 1, "... and stays at 4.10 V while worn");
	headset = QUEST2_WORN_NO; run(10);
	check(fv() == 0x32, "... taken off: not above it within 300 s");
	run(1);
	check(fv() == 0x47 && charging(), "... then up");
	defaults(); props = follow; res_code = 16090; worn_launch(3950000); headset = QUEST2_WORN_UNKNOWN; run(100);
	check(charging() && fv() == 0x32, "the proximity reading lost from the start: charging up to 4.10 V");
}

/* The hardware's own limits are the driver's to set; what can't be set or read keeps charging off */
static void test_start(void)
{
	static const struct { int addr; u8 val, want; const char *what; } other[] = {
		{ Q2CHG_WD_CFG_SNB, 0x7f, 0xff, "a watchdog whose bite doesn't stop charging" },
		{ Q2CHG_WD_CFG, 0x80, 0x42, "a watchdog that an input doesn't start" },
		{ Q2CHG_JEITA_THR, 0x22, 0x20, "the soft hot limit of a warm pack" },
		{ Q2CHG_JEITA_THR + 3, 0x2a, 0xcc, "the soft cold limit of a cold pack" },
		{ Q2CHG_JEITA_THR + 4, 0, 0x18, "another hard limit" },
		{ Q2CHG_SAFETY_TIMER_CFG, 3, 0x02, "another safety timer" },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(other); i++) {
		defaults(); hand_reg = other[i].addr; hand_val = other[i].val; launch(); run(20);
		check(regs[other[i].addr] == other[i].want && charging() && fv() == 0x32 && regs[Q2CHG_FCC_CFG] == 0x0a, other[i].what);
		launch_with(other[i].addr, false);
		check(!(regs[Q2CHG_CHG_EN_CMD] & 1) && fv() == 0x32 && status("state stopped") && status("enabled no") && !status("stop_reason none"),
		      "... that can't be written: charging off at probe, up to 4.10 V, and the status says so");
		run(20);
		check(!(regs[Q2CHG_CHG_EN_CMD] & 1) && last_pet == 10000, "... for good, the watchdog not fed");
	}

	defaults(); hand_fail_read = Q2CHG_FV_CFG; launch_with(Q2CHG_CHG_EN_CMD, false); run(20);
	check((regs[Q2CHG_CHG_EN_CMD] & 1) && status("enabled yes") && status("state stopped"),
	      "the handover can't be read, and the disable fails too: the status says that charging is still enabled");
	fail_write = 0; run(1);
	check(!(regs[Q2CHG_CHG_EN_CMD] & 1) && status("enabled no"), "... it is tried again until it takes");

	defaults(); hand_fv = 0x1e; launch_with(Q2CHG_FCC_CFG, false);
	check(fv() == 0x1e && status("state stopped"), "stopped at probe with a float voltage below 4.10 V: not raised");

	defaults(); hand_fail_read = Q2CHG_FV_CFG;
	check(!launch() && !(regs[Q2CHG_CHG_EN_CMD] & 1) && status("state stopped"), "the handover can't be read: charging off");
	defaults();
	check(!launch_with(Q2CHG_FCC_CFG, false) && !(regs[Q2CHG_CHG_EN_CMD] & 1) && fv() == 0x32 && status("state stopped"),
	      "the first current write fails: charging off");
}

static void test_gauge_missing(void)
{
	int i;

	defaults(); hand_no_gauge = true;
	check(!launch() && ka() && regs[Q2CHG_FCC_CFG] == 0x0a && fv() == 0x32, "no gauge at probe: 0.5 A and 4.10 V already");
	for (i = 0; i < 10; i++) {
		shim_ms += 200; one_pass();
	}
	check(charging() && ka()->state == Q2CHG_CHARGING, "... two seconds later: no stop yet");
	gauge_missing = false; shim_ms += 200; one_pass(); run(5);
	check(charging() && !bitten() && status("state charging"), "... it comes: charging goes on, the watchdog fed");

	defaults(); hand_no_gauge = true; launch(); shim_ms += 5000; one_pass();
	check(!charging() && ka()->state == Q2CHG_PAUSED, "no gauge after five seconds: off");
	run(3); gauge_missing = false; run(10);
	check(!charging() && status("state stopped"), "... nor a minute later: off until reboot");
	defaults(); hand_no_gauge = true; launch(); shim_ms += 5000; one_pass(); gauge_missing = false; run(2);
	check(charging(), "... it comes after ten: on again after two good samples");
}

/* A charger that can't be read, for a while */
static void test_charger_reads(void)
{
	u64 pet;
	int i;

	start(); fail_read = Q2CHG_FCC_CFG; fail_reads = 1; run(1);
	check(charging() && status("state charging"), "one failed read: tried again at once, charging goes on");

	start(); fail_read = Q2CHG_FCC_CFG; pet = last_pet; run(1);
	check(!charging() && ka()->state == Q2CHG_PAUSED && last_pet == pet, "a period that can't read the charger: off, not fed");
	fail_read = 0; run(1);
	check(!charging(), "... one good sample: still off");
	run(1);
	check(charging() && !bitten(), "... two: on again");
	for (i = 0; i < 50; i++) {
		fail_read = Q2CHG_FCC_CFG; run(1); fail_read = 0; run(3);
	}
	check(charging() && !bitten(), "... however often that happens");
	fail_read = Q2CHG_FCC_CFG; run(2); fail_read = 0; run(3);
	check(charging() && !bitten(), "two such periods in a row: on again");
	fail_read = Q2CHG_FCC_CFG; pet = last_pet; run(120);
	check(!charging() && !ka()->halted && last_pet == pet && status("state paused"), "an hour of them: off, not fed, not given up");
	fail_read = 0; run(3);
	check(charging() && !bitten() && status("state charging"), "... it can be read again: on, although the watchdog has bitten since");
	fail_read = Q2CHG_FCC_CFG; run(10); regs[Q2CHG_SAFETY_TIMER_CFG] = 0; fail_read = 0; run(20);
	check(!charging() && ka()->halted, "... but with another value than before: off until reboot");
	start(); fail_read = Q2CHG_FCC_CFG; run(3); regs[Q2CHG_DIE_TEMP_STATUS] = Q2CHG_DIE_TEMP_RST; run(1);
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x0a, "it can't be read and its chip gets hot: input limit 500 mA");
	fail_read = regs[Q2CHG_DIE_TEMP_STATUS] = 0; run(5);
	check(charging() && regs[Q2CHG_USBIN_ICL_CFG] == 0x1e, "... both over: charging, the limit back");

	start(); fail_read = Q2CHG_FCC_CFG; fail_write = Q2CHG_CHG_EN_CMD; run(1);
	check((regs[Q2CHG_CHG_EN_CMD] & 1) && !ka()->halted, "the disable fails with it: still on at first");
	fail_read = fail_write = 0; run(1);
	check(!(regs[Q2CHG_CHG_EN_CMD] & 1) && !ka()->halted, "... off in the next period");
	run(1);
	check(charging() && !bitten(), "... and on again after two good samples");
	defaults(); worn_launch(4150000); fail_read = Q2CHG_FCC_CFG; run(1); fail_read = 0; run(5);
	check(!charging() && status("state held-at-handover"), "handed over disabled: still off above 4.10 V after one");

	defaults(); props = "oculus,input-limit-from-source"; launch();
	fail_read = Q2CHG_LEGACY_CABLE; run(1);
	check(!charging() && !ka()->halted, "the input's source can't be read: off");
	fail_read = 0; run(2);
	check(charging(), "... on again");
}

#define FOLLOW "oculus,float-voltage-follow-stock "
#define A07 "oculus,charging-current-700ma "
#define A18 "oculus,charging-current-1800ma "
static int fcc(void) { return regs[Q2CHG_FCC_CFG]; }

/* Off the head, a good pack resistor, these properties; @hfv: the float voltage handed over */
static void start_props(const char *p, u8 hfv, int at_uv)
{
	defaults();
	props = p;
	res_code = 16090;
	headset = QUEST2_WORN_NO;
	hand_fv = hfv;
	hand_uv = at_uv;
	launch();
}

/* 0.70 and 1.80 A up to the float voltage that is allowed */
static void test_raised_current(void)
{
	static const struct { const char *props; u8 fcc; } steps[] = { { FOLLOW A07, 0x0e }, { FOLLOW A18, 0x24 } };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(steps); i++) {
		start_props(steps[i].props, 0x50, 4200000);
		check(fv() == 0x50 && fcc() == steps[i].fcc, "off the head at 4.20 V: the step's current with a 4.40 V float voltage");
		sensor(QUEST2_WORN_YES, QUEST2_WORN_EV_COVERED);
		check(fv() == 0x32 && fcc() == 0x0a && charging(), "... put on: 4.10 V at once, 0.5 A, no over-voltage");
		regs[Q2CHG_STATUS_2] = Q2CHG_BAT_OV; run(3);
		check(charging() && status("over_voltage_stops 0"), "... the charger's own bit above the new float voltage: still none");
		regs[Q2CHG_STATUS_2] = 0; uv = 4090000; run(1);
		check(fv() == 0x32 && fcc() == steps[i].fcc, "... below 4.10 V: the step's current, worn too");
		sensor(QUEST2_WORN_NO, 0); run(9);
		check(fv() == 0x32, "... off the head for less than five minutes: 4.10 V");
		run(3);
		check(fv() == 0x50 && fcc() == steps[i].fcc && charging(), "... for five: 4.40 V, at the step's current");
		start_props(steps[i].props, 0x48, 4300000);
		check(fv() == 0x48 && fcc() == steps[i].fcc, "an aged pack: its 4.32 V, at the step's current");
		uv = 4330000; run(1);
		check(charging() && fv() == 0x48, "... and never more");
		defaults(); props = steps[i].props; res_code = 16090; hand_fv = 0x32; headset = QUEST2_WORN_NO; launch(); run(12);
		check(fv() == 0x47 && fcc() == steps[i].fcc, "launched worn, the pack's age unknown: 4.31 V after five minutes");
		start_props(steps[i].props, 0x50, 4200000); res_code = 12000; run(1);
		check(fv() == 0x32 && fcc() == 0x0a, "the pack resistor out of range: 4.10 V, 0.5 A above it");
		start_props(steps[i].props, 0x50, 4200000);
		regs[Q2CHG_FCC_CFG] = 0x25; run(1);
		check(ka()->halted && !charging() && fv() == 0x32, "another current reads back: off for good, 4.10 V");
	}

	/* The vendor's pair for a cold or warm pack */
	start_props(FOLLOW A18, 0x50, 4200000);
	temp = 115; run(1);
	check(fv() == 0x46 && fcc() == 0x0e, "11.5 degC: 4.30 V and 0.70 A");
	temp = 130; run(1);
	check(fv() == 0x46 && fcc() == 0x0e, "... until above 13.5");
	temp = 136; run(1);
	check(fv() == 0x50 && fcc() == 0x24, "... then 4.40 V and 1.80 A");
	uv = 4350000; temp = 445; run(1);
	check(fv() == 0x46 && fcc() == 0x0a && charging(), "44.5 degC at 4.35 V: 4.30 V, 0.5 A above it, no over-voltage");
	temp = 451; run(1);
	check(!charging(), "45.1 degC: off");
	temp = 429; run(2);
	check(charging() && fv() == 0x50 && fcc() == 0x0a, "... 42.9 degC twice: on, 4.40 V, at 0.5 A");
	run(1);
	check(fcc() == 0x24, "... and at 1.80 A a period later");
}

/* A charger that doesn't hold its float voltage */
static void test_over_voltage(void)
{
	int i;

	start_props(FOLLOW A18, 0x47, 4300000);
	regs[Q2CHG_STATUS_2] = Q2CHG_BAT_OV; uv = 4349000; run(2);
	check(charging(), "4.31 V float voltage, 39 mV above it: charging");
	uv = 4350000; run(1);
	check(!charging() && status("over_voltage_stops 1") && status("state paused"), "... 40 mV above it: paused and counted");
	uv = 4330000; run(2);
	check(charging() && fcc() == 0x0a && fv() == 0x47, "... on again at 0.5 A until it reads below the float voltage");
	uv = 4350000; run(1);
	check(!charging() && status("over_voltage_stops 2"), "... again, at 0.5 A too: paused");
	uv = 4330000; run(2);
	check(charging(), "... on again");
	uv = 4350000; run(1);
	check(!charging() && status("state stopped") && !ka()->halted, "... the third time: off until reboot");
	uv = 4000000; regs[Q2CHG_STATUS_2] = 0; run(20);
	check(!charging(), "... and it stays off");

	start_props(A18, 0x50, 4000000);
	for (i = 0; i < 6; i++) {
		regs[Q2CHG_STATUS_2] = Q2CHG_BAT_OV; uv = 4150000; run(1);
		regs[Q2CHG_STATUS_2] = 0; uv = 4050000; run(25);
	}
	check(charging() && fcc() == 0x24 && status("over_voltage_stops 6"), "one every 13 minutes: charging goes on, all counted");

	start_props(FOLLOW A18, 0x50, 4390000);
	uv = 4401000; run(1);
	check(!charging() && status("voltage_stops 1") && status("over_voltage_stops 0"), "4.40 V float voltage: the 4.40 V limit acts, without the charger's bit");
}

/* The charger's own reading of the pack, with a gauge that repeats 30.0 degC */
static void test_pack_sensor(void)
{
	static const char * const p[] = { A07, A18, FOLLOW, FOLLOW A07, FOLLOW A18 };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(p); i++) {
		start_props(p[i], 0x50, 3900000);
		regs[Q2CHG_STATUS_7] = Q2CHG_PACK_WARM; run(1);
		check(!charging() && !status("temp_stops 0") && status("state paused"), "too warm at the charger, 30.0 degC on the gauge: off");
		run(5);
		check(!charging(), "... for as long as that lasts");
		regs[Q2CHG_STATUS_7] = 0; run(1);
		check(!charging(), "... and for one good sample");
		run(1);
		check(charging(), "... on at the second");
		regs[Q2CHG_STATUS_7] = Q2CHG_PACK_COOL; run(1);
		check(charging() && fv() <= 0x46 && fcc() <= 0x0e, "too cool there: at most 0.70 A and 4.30 V");
		regs[Q2CHG_STATUS_7] = Q2CHG_PACK_COOL | Q2CHG_PACK_COLD; run(1);
		check(!charging(), "... beyond the hard threshold: off");
	}
	start(); regs[Q2CHG_STATUS_7] = Q2CHG_PACK_WARM; run(2);
	check(charging() && fcc() == 0x0a && fv() == 0x32, "the default setting goes by the gauge alone, as before");
}

/* A source with a 3 A resistor, plugged in under Linux */
static void replug_3a(int volts_uv)
{
	regs[Q2CHG_USBIN_INT_RT_STS] = 0; run(1);
	vin_uv = volts_uv;
	regs[Q2CHG_USBIN_INT_RT_STS] = Q2CHG_USBIN_PLUGIN; regs[Q2CHG_TYPEC_SNK_STATUS] = Q2CHG_TYPEC_RP_3P0; run(1);
}

static void test_input_voltage(void)
{
	static const char limit[] = "oculus,input-limit-from-source " A18;
	static const int refused[] = { -1, 500000, 5510000, 9000000 };
	unsigned int i;

	defaults(); props = limit; vin_uv = 5000000; hand_reg = Q2CHG_AICL_OPTIONS; hand_val = 0xd4; launch();
	regs[Q2CHG_TYPEC_SNK_STATUS] = Q2CHG_TYPEC_RP_3P0; run(2);
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x1e, "no replug yet: the handover's 1.5 A, whatever the source shows");
	replug_3a(5100000);
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x3c && status("input_voltage_uV 5100000"), "a 3 A source at 5.1 V: 3.0 A");
	vin_uv = 9000000; run(1);
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x1e && charging(), "... at 9 V: back to 1.5 A in the next period");
	vin_uv = 5100000; run(1); regs[Q2CHG_DIE_TEMP_STATUS] = Q2CHG_DIE_TEMP_RST; run(1);
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x0a && !charging(), "... the charger chip too hot: 500 mA, charging off");
	regs[Q2CHG_DIE_TEMP_STATUS] = 0; run(2);
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x3c && charging() && fcc() == 0x24, "... not hot twice: 3.0 A and 1.80 A again");
	regs[Q2CHG_USBIN_ICL_CFG] = 0x3d; run(1);
	check(ka()->halted && !charging() && regs[Q2CHG_USBIN_ICL_CFG] == 0x1e, "... another limit reads back: off for good, the raise taken back");
	for (i = 0; i < ARRAY_SIZE(refused); i++) {
		defaults(); props = limit; vin_uv = 5000000; hand_reg = Q2CHG_AICL_OPTIONS; hand_val = 0xd4; launch();
		replug_3a(refused[i]);
		check(regs[Q2CHG_USBIN_ICL_CFG] == 0x1e && charging() && !ka()->halted, "a 3 A source with no reading, or not at 5 V: 1.5 A");
	}
	defaults(); props = limit; hand_reg = Q2CHG_AICL_OPTIONS; hand_val = 0xd4; launch();
	replug_3a(0);
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x1e, "no input-voltage node: no raise");
}

/* The readings alone, without oculus,input-limit-from-source: they are shown, and no limit follows them */
static void test_input_readings(void)
{
	static const int volts[] = { 5000000, 9000000, -1 };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(volts); i++) {
		defaults(); props = A18; vin_uv = 5000000; iin_uv = 300000;
		hand_reg = Q2CHG_AICL_OPTIONS; hand_val = 0xd4; launch(); run(1);
		check(status("input_voltage_uV 5000000") && status("input_current_uA 1500000"), "5.0 V and 1.5 A are shown");
		replug_3a(volts[i]); run(3);
		check(regs[Q2CHG_USBIN_ICL_CFG] == 0x1e && !writes[Q2CHG_USBIN_ICL_CFG] && fcc() == 0x24 && charging(),
		      "a 3 A source at 5 V, 9 V or unread: the input limit is never written");
	}
	iin_uv = -1; run(2);
	check(status("input_current_uA 0") && charging() && !ka()->halted, "a failed current read: 0, and charging goes on");
	iin_uv = 300000; regs[Q2CHG_USBIN_INT_RT_STS] = 0; run(1);
	check(status("input_current_uA 0") && status("input_voltage_uV 0"), "nothing plugged in: both 0");
}

/* The next period comes only after @ms */
static void late(u64 ms)
{
	shim_ms += ms;
	one_pass();
}

/* A watchdog bite: charging starts again when late feeding explains it, and not otherwise */
static void test_bite(void)
{
	u64 pet;
	int i;

	start(); run(4); late(150000);
	check(!charging() && status("state paused") && !status("stop_reason none"), "a period 150 s late, bitten: paused, and the status says so");
	run(1);
	check(!charging(), "... fed on time once: still off");
	run(1);
	check(charging() && !bitten(), "... twice, all else good: on again");
	for (i = 0; i < 50; i++) {
		late(150000); run(2);
	}
	check(charging() && !bitten(), "... however often that happens");
	for (i = 0, restarts = 0; i < 20; i++)
		late(150000);
	check(!charging() && !restarts, "while every period is late: off");
	run(2);
	check(charging(), "... on once they are not");

	start(); late(150000); temp = 440; run(5);
	check(!charging(), "bitten, then the battery at 44.0 degC: off");
	temp = 300; run(2);
	check(charging(), "... on once it is cool");
	start(); late(150000); regs[Q2CHG_WD_CFG_SNB] = 0x7f; run(5);
	check(!charging() && ka()->halted, "bitten, and the watchdog's setup changed: off until reboot");

	defaults(); hand_bitten = true; launch();
	check(!charging() && status("state paused"), "handed over bitten: paused");
	run(2);
	check(charging() && regs[Q2CHG_FCC_CFG] == 0x0a && fv() == 0x32, "... on at this driver's limits");

	start(); run(1); pets_lost = true; restarts = 0; run(100);
	check(!charging() && !restarts && status("state stopped"), "feeds that don't reach the watchdog: off, not started again and again");
	start(); run(1); bite = true; restarts = 0; run(100);
	check(!charging() && !restarts && status("state stopped"), "disabled by the charger though fed on time: the same");
	temp = 460; run(3); temp = 300; run(5);
	check(!charging() && !restarts, "... nor after the battery was hot and is cool again");
	regs[Q2CHG_USBIN_INT_RT_STS] = 0; quest2_charger_sleep_begin(); quest2_charger_sleep_end(); run(5);
	regs[Q2CHG_USBIN_INT_RT_STS] = Q2CHG_USBIN_PLUGIN; run(5);
	check(!charging() && !restarts, "... nor after a suspend and a new plug-in");
	start(); run(1); bite = true; temp = 460; run(1); temp = 300; run(5);
	check(!charging(), "... nor if the battery is hot in the period that finds it");

	start(); fail_write = Q2CHG_WD_PET; run(10); pet = last_pet;
	check(!charging() && status("state paused") && status("petting failing"), "feeds that fail: bitten, off");
	fail_write = 0; run(2);
	check(!charging() && last_pet > pet, "... one that works: still off");
	run(1);
	check(charging() && !bitten(), "... fed on time again: on");

	start(); run(1); shim_ms += 150000; bitten(); regs[Q2CHG_USBIN_INT_RT_STS] = 0; one_pass(); run(5);
	regs[Q2CHG_USBIN_INT_RT_STS] = Q2CHG_USBIN_PLUGIN; run(4);
	check(charging() && !bitten(), "bitten for a late feed, the cable out before anyone looked, and in later: on again");
}

/* A plug-in @ms before the next period, which takes the charger @settle to charge from */
static void plug_in(u64 ms, u64 settle)
{
	plug_ms = shim_ms + 30000 - ms;
	settle_ms = settle;
	run(1);
}

/* The charger reads disabled for a moment after a plug-in: that is no watchdog bite */
static void test_plug_in(void)
{
	int i, n;

	start(); run(3); restarts = 0; plug_in(1000, 3000);
	check(charging() && status("state charging") && status("bites 0"), "a look 1 s after a plug-in: no bite, charging stays on");
	run(1);
	check(charging() && status("state charging") && status("charge_state 3") && status("bites 0") && !restarts, "... and the next one finds it charging");

	for (i = 0, n = 0; i < 100; i++) {
		plug_in(1000, 3000);
		n += charging() && status("state charging") && status("bites 0");
	}
	check(n == 100 && !restarts, "100 plug-ins, each 1 s before a look: the same");
	for (i = 0, n = 0; i < 100; i++) {
		regs[Q2CHG_USBIN_INT_RT_STS] = i & 1 ? Q2CHG_USBIN_PLUGIN : 0;
		plug_in(500, 3000);
		n += (regs[Q2CHG_CHG_EN_CMD] & 1) && status("state charging");
	}
	run(1);
	check(n == 100 && charging() && !restarts && status("bites 0"), "... with the cable out at every other look: the same");

	start(); run(3); plug_in(1000, 40000); run(1);
	check(charging() && status("state charging") && status("bites 0") && !said("fed late"), "a plug-in that takes 40 s: the same, the watchdog fed on time");

	start(); run(3); plug_ms = shim_ms; settle_ms = 3000; sensor(QUEST2_WORN_YES, QUEST2_WORN_EV_COVERED); sensor(QUEST2_WORN_NO, QUEST2_WORN_EV_COVERED);
	check(charging() && status("state charging") && status("bites 0"), "two looks within 2 s of a plug-in: the same");

	start(); run(3); temp = 460; plug_in(1000, 3000);
	check(!charging() && status("state paused") && status("bites 0"), "a plug-in with the battery at 46.0 degC: paused for that");
	temp = 300; run(2);
	check(charging(), "... on once it is cool");
	start(); run(3); regs[Q2CHG_DIE_TEMP_STATUS] = Q2CHG_DIE_TEMP_RST; plug_in(1000, 3000);
	check(!charging() && status("state paused") && regs[Q2CHG_USBIN_ICL_CFG] == 0x0a, "... with the charger chip hot: paused, input limit 500 mA");
	regs[Q2CHG_DIE_TEMP_STATUS] = 0; run(2);
	check(charging(), "... on once it is cool");

	start(); run(1); bite = true; restarts = 0; run(1);
	check((regs[Q2CHG_CHG_EN_CMD] & 1) && status("bites 0"), "disabled by the charger though fed on time: the first look doesn't decide");
	run(1);
	check(!(regs[Q2CHG_CHG_EN_CMD] & 1) && !restarts && status("state stopped") && status("bites 1"), "... the next one does: off until reboot");
	start(); run(1); bite = true; restarts = 0; temp = 460; run(1);
	check(!(regs[Q2CHG_CHG_EN_CMD] & 1) && !restarts && status("state stopped"), "... the first one if the battery is hot: off until reboot");
	start(); run(3); plug_in(1000, 3000); bite = true; restarts = 0; run(2);
	check(!charging() && !restarts && status("state stopped"), "... right after a plug-in too");
	start(); run(1); bite = true; restarts = 0; run(1); fail_in_sleep = true; run(1);
	check(status("state charging") && !fail_in_sleep, "... a failed read while it is looked at: not decided");
	run(1);
	check(!charging() && !restarts && status("state stopped"), "... but in the next period");
	start(); run(1); shim_ms += 150000; bitten(); plug_ms = shim_ms - 1000; settle_ms = 3000; one_pass();
	check(!charging() && status("state paused") && status("bites 1"), "bitten for a late feed, and a plug-in: paused at once");
	run(2);
	check(charging(), "... on again");
}

/* The enable command off while the keepalive has it on */
static void test_enable_lost(void)
{
	start(); run(1); regs[Q2CHG_CHG_EN_CMD] = 0; run(1);
	check(charging() && !ka()->halted, "charging found switched off: on again");
	regs[Q2CHG_CHG_EN_CMD] = 0; temp = 460; run(3);
	check(!charging(), "... not at 46.0 degC");
	start(); run(1); regs[Q2CHG_CHG_EN_CMD] = 0; fail_write = Q2CHG_WD_PET; shim_ms += 100000; one_pass(); run(1);
	check(!charging(), "... not while the watchdog isn't fed on time");
	start(); run(1); regs[Q2CHG_CHG_EN_CMD] = 0; bend_addr = Q2CHG_CHG_EN_CMD; bend_from = 1; bend_to = 0; run(5);
	check(!charging() && status("state stopped"), "... and if that doesn't take: off until reboot, and the status says so");
}

/* One or two wrong readings or failed writes, then good ones */
static void test_retries(void)
{
	static const int written[] = { Q2CHG_CHG_EN_CMD, Q2CHG_FCC_CFG, Q2CHG_FV_CFG };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(written); i++) {
		defaults(); hand_fail_writes = 2; launch_with(written[i], false); run(2);
		temp = 460; run(1);
		check(!charging() && !ka()->halted, "two failed writes at a register's first change: tried again");
		temp = 300; run(2);
		check(charging() && !ka()->halted, "... charging as if there had been none");
	}
	start(); regs[Q2CHG_USBIN_INT_RT_STS] = 0; fail_write = Q2CHG_CHG_EN_CMD; run(1);
	check(quest2_charger_sleep_begin() && !ka()->halted, "a suspend whose disable fails: refused");
	run(5);
	check(regs[Q2CHG_CHG_EN_CMD] & 1 && !ka()->halted && status("state charging"), "... and only that: charging stays on");
}

/* What a stop until reboot leaves to do: the chip's heat, and suspends */
static void test_after_a_halt(void)
{
	u64 pet;

	start(); run(1); regs[Q2CHG_SAFETY_TIMER_CFG] = 0; run(5); pet = last_pet;
	regs[Q2CHG_DIE_TEMP_STATUS] = Q2CHG_DIE_TEMP_RST; run(1);
	check(ka()->halted && regs[Q2CHG_USBIN_ICL_CFG] == 0x0a && last_pet == pet, "stopped until reboot, the chip hot: input limit 500 mA, still not fed");
	regs[Q2CHG_DIE_TEMP_STATUS] = 0; run(1);
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x0a, "... not hot once: still");
	run(1);
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x1e && !(regs[Q2CHG_CHG_EN_CMD] & 1), "... twice: back to the handover's, charging off");
	regs[Q2CHG_USBIN_ICL_CFG] = 0x02; regs[Q2CHG_DIE_TEMP_STATUS] = Q2CHG_DIE_TEMP_SHDN; run(1);
	regs[Q2CHG_DIE_TEMP_STATUS] = 0; run(5);
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x02, "a limit lower than that already: left alone");

	defaults(); launch_with(Q2CHG_FCC_CFG, false); regs[Q2CHG_DIE_TEMP_STATUS] = Q2CHG_DIE_TEMP_RST; run(1);
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x0a, "stopped at probe, the chip hot later: input limit 500 mA");
	regs[Q2CHG_USBIN_INT_RT_STS] = 0;
	check(!quest2_charger_sleep_begin() && !(regs[Q2CHG_CHG_EN_CMD] & 1), "stopped at probe, no cable: may suspend, charging off");
	quest2_charger_sleep_end(); run(5);
	check(!(regs[Q2CHG_CHG_EN_CMD] & 1) && last_pet == 10000, "... still off after it, and not fed");
	regs[Q2CHG_USBIN_INT_RT_STS] = Q2CHG_USBIN_PLUGIN;
	check(quest2_charger_sleep_begin() == -EBUSY, "... not with a cable in");
	defaults(); hand_fail_read = Q2CHG_FV_CFG; launch_with(Q2CHG_CHG_EN_CMD, false); fail_read = 0;
	regs[Q2CHG_USBIN_INT_RT_STS] = 0;
	check(quest2_charger_sleep_begin(), "... nor while charging can't be turned off");

	defaults(); hand_fail_read = Q2CHG_REVID_TYPE;
	check(!launch() && !(regs[Q2CHG_CHG_EN_CMD] & 1) && status("state stopped"), "the PMIC can't be identified: charging off, and the status says so");
	check(quest2_charger_sleep_begin() == -ENODEV, "... no suspend while it can't");
	defaults(); hand_fail_read = Q2CHG_REVID_TYPE; launch_with(Q2CHG_CHG_EN_CMD, false);
	regs[Q2CHG_REVID_SUBTYPE] = 0x1e; fail_read = fail_write = 0; run(5);
	check(regs[Q2CHG_CHG_EN_CMD] & 1 && !shim_scheduled, "... it turns out to be another chip: nothing written after that");
	regs[Q2CHG_USBIN_INT_RT_STS] = 0;
	check(quest2_charger_sleep_begin() == -ENODEV && regs[Q2CHG_CHG_EN_CMD] & 1 && regs[Q2CHG_USBIN_ICL_CFG] == 0x1e && !shim_scheduled,
	      "... nor by a suspend, which is refused");
	defaults(); hand_reg = Q2CHG_REVID_SUBTYPE; hand_val = 0x1e;
	check(launch() == -ENODEV && regs[Q2CHG_CHG_EN_CMD] & 1 && regs[Q2CHG_FCC_CFG] == 0x24, "another chip from the start: nothing written");
}

static void test_bad_samples(void)
{
	int i;

	start(); uv = 0; run(1);
	check(!charging() && ka()->state == Q2CHG_PAUSED, "a gauge voltage of 0 is a failed read: off");
	start(); gauge_err = -EIO; run(1);
	check(!charging() && ka()->state == Q2CHG_PAUSED && said("battery gauge read failed"),
	      "one failed gauge read: off at once");
	gauge_err = 0; run(1);
	check(!charging(), "... one good read: still off");
	run(1);
	check(charging(), "... two: on again");
	gauge_err = -EIO; run(2); gauge_err = 0; run(2);
	check(charging(), "two failed reads in a row: on again after two good ones");
	gauge_err = -EIO; run(3); gauge_err = 0; run(20);
	check(!charging() && !bitten() && ka()->state == Q2CHG_STOPPED, "three in a row, a minute: off until reboot");

	start(); uv = 4400001; run(1);
	check(!charging() && said("4400001 uV"), "above 4.400 V: off at once, with the reading");
	uv = 4390000; run(2);
	check(charging(), "... on again after two samples within it");
	uv = 4410000; run(3); uv = 3900000; run(20);
	check(!charging() && !bitten() && ka()->state == Q2CHG_STOPPED, "three samples above it in a row: off until reboot");

	start();
	for (i = 0; i < 3 && ka()->state != Q2CHG_STOPPED; i++) {
		uv = 4410000; run(1); uv = 4390000; run(2);
	}
	check(!charging() && ka()->state == Q2CHG_STOPPED && i == 3, "above it again right after each resume: off at the third");
	start();
	for (i = 0; i < 10; i++) {
		uv = 4410000; run(1); uv = 4390000; run(30);
	}
	check(charging(), "a single high sample every quarter of an hour: goes on");

	start(); regs[Q2CHG_USBIN_INT_RT_STS] = 0; gauge_err = -EIO;
	for (i = 0; i < 5; i++) {
		quest2_charger_sleep_begin(); shim_ms += 1000; quest2_charger_sleep_end(); one_pass();
	}
	check(!charging() && ka()->state == Q2CHG_PAUSED, "passes right after each other don't count as more failures");
	gauge_err = 0; quest2_charger_sleep_begin(); quest2_charger_sleep_end(); one_pass();
	check(!charging(), "... nor as more good reads");
	run(2);
	check(charging(), "... on again after two periods");
}

static void test_disable_read_back(void)
{
	start(); bend_addr = Q2CHG_CHG_EN_CMD; bend_from = 0; bend_to = 1; temp = 460; run(1);
	check(ka()->halted && charging(), "a pause whose disable doesn't take: halted, still charging at first");
	run(5);
	check(!charging() && bitten(), "... the watchdog's bite then stops it");
	start(); temp = 460; run(1); regs[Q2CHG_CHG_EN_CMD] = 1; run(1);
	check(!charging() && ka()->halted && said("charging enable changed"), "paused, and something enables charging: halted");
	start(); gauge_err = -EIO; run(3); regs[Q2CHG_CHG_EN_CMD] = 1; run(1);
	check(!charging() && ka()->halted, "the same when stopped until reboot");
	defaults(); worn_launch(4150000); run(1); regs[Q2CHG_CHG_EN_CMD] = 1; run(1);
	check(!charging() && ka()->halted, "the same when handed over disabled");
}

static void test_aged(void)
{
	static const u8 aged[] = { 0x4b, 0x4a, 0x48, 0x47 };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(aged); i++) {
		defaults(); hand_fv = aged[i]; launch(); run(20);
		check(ka() && charging() && fv() == 0x32, "an aged pack's handover: charging, up to 4.10 V");
		defaults(); props = "oculus,float-voltage-follow-stock"; res_code = 16090; headset = QUEST2_WORN_NO;
		pack_age = 0; hand_fv = aged[i]; launch(); run(20);
		check(ka() && charging() && fv() == aged[i], "... with the vendor's float voltage: kept");
		sensor(QUEST2_WORN_YES, QUEST2_WORN_EV_COVERED);
		headset = QUEST2_WORN_NO; run(12);
		check(ka() && fv() == aged[i], "... and back to that, not higher, whatever the age property says");
	}
}

/* Another float voltage than Android's usual ones, and the first write at probe */
static void test_handover_float(void)
{
	static const u8 other[] = { 0x00, 0x31, 0x33, 0x49, 0x51, 0xff };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(other); i++) {
		defaults(); hand_fv = other[i]; launch();
		check(ka() && fv() == 0x32 && regs[Q2CHG_FCC_CFG] == 0x0a, "another float voltage: 4.10 V at probe");
		run(20);
		check(ka() && charging() && !bitten() && status("handover unknown"), "... charging, and the status says so");
		defaults(); props = "oculus,float-voltage-follow-stock"; res_code = 16090; hand_fv = other[i];
		headset = QUEST2_WORN_YES; launch(); run(30);
		check(ka() && charging() && fv() == 0x32, "... worn, with the vendor's float voltage: 4.10 V");
		headset = QUEST2_WORN_UNKNOWN; run(30);
		check(ka() && charging() && fv() == 0x32, "... the proximity reading lost: 4.10 V");
		headset = QUEST2_WORN_NO; run(10);
		check(ka() && fv() == 0x32, "... off the head: not above it within 300 s");
		run(1);
		check(ka() && fv() == 0x47 && charging(), "... then the vendor's for the pack's age, here unknown: 4.31 V");

		defaults(); hand_fv = other[i]; launch_with(Q2CHG_FV_CFG, false); run(20);
		check(ka() && ka()->halted && !charging() && last_pet == 10000 && said("float voltage write failed"),
		      "... and the write fails: no charging, the watchdog not fed");
		defaults(); hand_fv = other[i]; launch_with(Q2CHG_FV_CFG, true); run(20);
		check(ka() && ka()->halted && !charging() && last_pet == 10000, "... or it reads back as another value: the same");
	}

	defaults(); launch_with(Q2CHG_FV_CFG, false);
	check(ka()->halted && !(regs[Q2CHG_CHG_EN_CMD] & 1) && fv() == 0x50, "the first write from 4.40 V fails: halted, off");
	check(ka()->fv_target == 0x50 && said("back to 4100 mV after the stop: -5"), "... tried again by the halt, and logged as failed");
	defaults(); hand_fail_writes = 3; launch_with(Q2CHG_FV_CFG, false);
	check(ka()->halted && fv() == 0x32 && !(regs[Q2CHG_CHG_EN_CMD] & 1), "... it fails three times: the halt lowers it to 4.10 V");
	defaults(); hand_fv = 0x51; hand_en = 0; launch_with(Q2CHG_FV_CFG, true); run(20);
	check(!(regs[Q2CHG_CHG_EN_CMD] & 1), "handed over disabled and the write unconfirmed: never enabled");
}

static void test_follow(void)
{
	u64 pet;

	start_follow(); run(20);
	check(fv() == 0x50 && charging() && regs[Q2CHG_FCC_CFG] == 0x0a, "off the head: 4.40 V stays, at 0.5 A");
	sensor(QUEST2_WORN_YES, QUEST2_WORN_EV_COVERED);
	check(fv() == 0x32 && charging(), "covered: 4.10 V in the pass that follows at once");
	run(20);
	check(fv() == 0x32, "... for as long as it is worn");
	headset = QUEST2_WORN_NO; run(10);
	check(fv() == 0x32, "uncovered: not within 300 s");
	full = true; run(1);
	check(fv() == 0x50 && charging() && restarts == 1, "... then 4.40 V again, and a finished charge is started again");
	full = false; sensor(QUEST2_WORN_UNKNOWN, QUEST2_WORN_EV_LOST);
	check(fv() == 0x32, "the reading lost: 4.10 V");
	headset = QUEST2_WORN_NO; run(10); cover_midway = true; run(1);
	check(fv() == 0x32, "covered in the middle of the pass that would raise it: not raised");
	one_pass(); run(20);
	check(fv() == 0x32 && !ka()->halted, "... nor later while worn");

	start_follow(); sensor(QUEST2_WORN_YES, QUEST2_WORN_EV_COVERED); headset = QUEST2_WORN_NO;
	bend_addr = Q2CHG_FV_CFG; bend_from = 0x50; bend_to = 0x4f; run(11);
	check(fv() == 0x32 && !ka()->halted && said("raise to 4400 mV failed"), "a raise that reads back wrong: 4.10 V");
	bend_addr = 0; run(40);
	check(fv() == 0x32 && charging(), "... until reboot, still charging");
	start_follow(); res_code = 1000; run(1);
	check(fv() == 0x32, "the pack resistor out of range: 4.10 V");
	res_code = 16090; run(40);
	check(fv() == 0x32, "... until reboot");
	start_follow(); res_code = -1; run(1);
	check(fv() == 0x32, "the pack resistor unreadable: 4.10 V");

	defaults(); props = "oculus,float-voltage-follow-stock"; res_code = 16090; worn_launch(4250000); run(5);
	check(!charging() && fv() == 0x32, "launched worn at 4.25 V: 4.10 V, off");
	headset = QUEST2_WORN_NO; run(12);
	check(charging() && fv() == 0x47, "... off the head for 300 s: 4.31 V for a pack of unknown age, and on");
	uv = 4300000; run(20);
	check(charging() && restarts == 1, "... enabled once");
	defaults(); props = "oculus,float-voltage-follow-stock"; res_code = 16090; pack_age = 0;
	worn_launch(4400000); headset = QUEST2_WORN_NO; run(20);
	check(!charging() && fv() == 0x50, "launched worn at 4.40 V: not enabled with the battery at the float voltage");
	uv = 4390000; run(1);
	check(charging(), "... enabled below it");

	start_follow(); run(2); regs[Q2CHG_SAFETY_TIMER_CFG] = 0; run(1);
	check(!charging() && ka()->halted && fv() == 0x32, "a halt with 4.40 V in place: off, and back to 4.10 V");
	pet = last_pet; run(5);
	check(last_pet == pet && bitten(), "... the watchdog no longer fed");
	start_follow(); run(2); fail_write = Q2CHG_FV_CFG; sensor(QUEST2_WORN_YES, QUEST2_WORN_EV_COVERED);
	check(!charging() && ka()->halted, "lowering that fails: halted, off");
}

/* A raised float voltage with a cold or warm pack */
static void test_float_temp(void)
{
	static const struct { int in, before, back, end; } side[] = {
		{ 115, 116, 135, 136 }, { 445, 444, 430, 429 },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(side); i++) {
		start_follow(); temp = side[i].before; run(5);
		check(fv() == 0x50 && charging(), "off the head, just not cold (warm): 4.40 V");
		temp = side[i].in; run(1);
		check(fv() == 0x46 && charging() && status("float_set_mV 4300") && status("float_follow battery cold or warm"),
		      "11.5 (44.5) degC: 4.30 V in the same pass, charging, and the status says so");
		temp = side[i].back; run(20);
		check(fv() == 0x46 && charging(), "... still at 13.5 (43.0) degC");
		full = true; temp = side[i].end; run(1);
		check(fv() == 0x50 && charging() && restarts == 1, "... past that 4.40 V again, a finished charge started again");
		full = false; temp = side[i].in; run(1); sensor(QUEST2_WORN_YES, QUEST2_WORN_EV_COVERED);
		check(fv() == 0x32, "... worn meanwhile: 4.10 V");
		headset = QUEST2_WORN_NO; run(10);
		check(fv() == 0x32, "... off the head: not above it within 300 s");
		run(1);
		check(fv() == 0x46, "... then 4.30 V while it is still cold (warm)");

		start_follow(); run(2); temp = side[i].in; fail_write = Q2CHG_FV_CFG; run(1);
		check(!charging() && ka()->halted, "... lowering it fails: halted, off");
		start_follow(); run(2); temp = side[i].in; run(1); temp = side[i].end;
		bend_addr = Q2CHG_FV_CFG; bend_from = 0x50; bend_to = 0x4f; run(1);
		check(fv() == 0x32 && charging() && !ka()->halted, "... raising it again reads back wrong: 4.10 V");
		bend_addr = 0; run(40);
		check(fv() == 0x32, "... until reboot");
		start(); temp = side[i].in; run(5);
		check(fv() == 0x32 && charging(), "the default setting: 4.10 V, as at any temperature");
	}

	defaults(); props = "oculus,float-voltage-follow-stock"; res_code = 16090; headset = QUEST2_WORN_NO; hand_fv = 0x47;
	launch(); temp = 110; run(5);
	check(fv() == 0x46, "an aged pack's 4.31 V, cold: 4.30 V");
	temp = 200; run(1);
	check(fv() == 0x47, "... and back to its own 4.31 V, not higher");
	start_follow(); temp = 110; run(1); gauge_err = -EIO; run(1); gauge_err = 0; temp = 125; run(3);
	check(fv() == 0x32 && charging(), "a failed gauge read while cold: 4.10 V, as at any temperature");
	run(15);
	check(fv() == 0x46, "... then 4.30 V: still cold until above 13.5 degC");
	start_follow(); temp = 440; run(2); temp = 460; run(1); temp = 429; run(2);
	check(fv() == 0x50 && charging(), "after a pause for heat, at 42.9 degC: 4.40 V, on again");
}

/* The headset started from its boot loader: unlike the vendor's kernel's, its setup is unknown. Here every bit differs. */
static void bootloader_launch(int bad_write, int icl)
{
	launch_setup = 2;
	launch_icl = icl;
	launch_with(bad_write, false);
	launch_setup = 0;
}

static void test_bootloader(void)
{
	static const char prop[] = "oculus,bootloader-handover";
	static const char prop_follow[] = "oculus,bootloader-handover oculus,float-voltage-follow-stock";
	static const u8 fvs[] = { 0x32, 0x50, 0x4b, 0x47, 0x00, 0xff };
	const struct q2chg_setup *r;
	unsigned int i, wrong, touched;
	char buf[4096];

	defaults(); bootloader_launch(0, 0x1e); run(10);
	for (i = touched = 0; i < ARRAY_SIZE(q2chg_setup_stock); i++)
		touched += writes[q2chg_setup_stock[i].addr];
	check(charging() && !touched, "another setup without the property: none of it written");
	charger_setup_show(&sdev.dev, NULL, buf);
	check(strstr(buf, "differs") && !strstr(buf, "same"), "... charger_setup shows that it differs");
	fail_read = q2chg_setup_stock[0].addr;
	charger_setup_show(&sdev.dev, NULL, buf);
	check(strstr(buf, "err=-5"), "... and a register that can't be read");

	defaults(); props = prop; bootloader_launch(0, 0x1e); run(10);
	for (i = wrong = 0; i < ARRAY_SIZE(q2chg_setup_stock); i++) {
		r = &q2chg_setup_stock[i];
		/* The bits outside the mask stay, and so does what is only compared */
		wrong += regs[r->addr] != (r->set ? (u8)((~r->val & ~r->mask) | r->val) : (u8)~r->val);
	}
	check(charging() && !wrong && regs[Q2CHG_FCC_CFG] == 0x0a && fv() == 0x32,
	      "with it: the setup's bits set, no others, then 0.5 A and 4.10 V");
	check(regs[Q2CHG_USBIN_ICL_CFG] == 0x1e && !writes[Q2CHG_USBIN_ICL_CFG], "... an input limit of 1.5 A stays");

	defaults(); props = prop; bootloader_launch(0, 0x3c); run(10);
	check(charging() && regs[Q2CHG_USBIN_ICL_CFG] == 0x1e, "... one of 3.0 A goes down to 1.5 A");
	defaults(); props = prop; bootloader_launch(0, 0x0a); run(10);
	check(charging() && regs[Q2CHG_USBIN_ICL_CFG] == 0x0a, "... one of 0.5 A is not raised");

	/* As the vendor's kernel leaves it */
	defaults(); props = prop; launch_setup = 3; launch(); launch_setup = 0; run(10);
	for (i = touched = 0; i < ARRAY_SIZE(q2chg_setup_stock); i++)
		touched += writes[q2chg_setup_stock[i].addr];
	charger_setup_show(&sdev.dev, NULL, buf);
	check(charging() && !touched && !strstr(buf, "differs"), "with it, on the vendor's setup: nothing of it written");

	for (i = 0; i < ARRAY_SIZE(q2chg_setup_stock); i++) {
		r = &q2chg_setup_stock[i];
		if (!r->set)
			continue;
		defaults(); props = prop; bootloader_launch(r->addr, 0x1e); run(20);
		if (charging() || !ka()->halted || last_pet != 10000)
			break;
	}
	check(i == ARRAY_SIZE(q2chg_setup_stock), "one of its writes fails: no charging, the watchdog not fed");
	defaults(); props = prop; bootloader_launch(Q2CHG_USBIN_ICL_CFG, 0x3c); run(20);
	check(!charging() && ka()->halted, "the input limit can't be lowered: the same");

	/* The float voltage it finds is no verdict on the pack */
	for (i = wrong = 0; i < ARRAY_SIZE(fvs); i++) {
		defaults(); props = prop_follow; res_code = 16090; headset = QUEST2_WORN_NO; hand_fv = fvs[i];
		bootloader_launch(0, 0x1e);
		wrong += fv() != 0x32;
		run(20);
		wrong += fv() != 0x47 || !charging();
	}
	check(!wrong, "any float voltage found, the pack's age unknown: 4.10 V first, off the head at most 4.31 V");
	defaults(); props = prop_follow; res_code = 16090; headset = QUEST2_WORN_YES; bootloader_launch(0, 0x1e); run(20);
	check(fv() == 0x32, "... worn: 4.10 V");
}

int main(void)
{
	static const struct { int addr; u8 val; const char *why; } changed[] = {
		{ Q2CHG_FCC_CFG, 0x24, "fast-charge current changed" },
		{ Q2CHG_FV_CFG, 0x50, "float voltage changed" },
		{ Q2CHG_WD_CFG_SNB, 0, "watchdog config changed" },
		{ Q2CHG_JEITA_THR, 0, "JEITA thresholds changed" },
		{ Q2CHG_SAFETY_TIMER_CFG, 0, "safety timer changed" },
	};
	char buf[4096];
	unsigned int i;
	u64 pet;

	check(!start() && ka() && charging() && regs[Q2CHG_FCC_CFG] == 0x0a && regs[Q2CHG_FV_CFG] == 0x32,
	      "start: charging at 0.5 A up to 4.10 V");
	run(20);
	check(charging() && !bitten(), "ten minutes in range: charging, the watchdog fed");

	temp = 450; run(2);
	check(charging(), "45.0 degC: charging");
	temp = 451; run(1);
	check(!charging() && said("at 45.1 degC (limits 100..450"), "45.1 degC: paused, with the reading and the limits");
	temp = 431; run(5);
	check(!charging(), "43.1 degC: still paused");
	temp = 430; run(1);
	check(!charging(), "43.0 degC, one sample: still paused");
	temp = 440; run(1); temp = 430; run(1);
	check(!charging(), "a warm sample in between starts the count again");
	run(1);
	check(charging() && said("charging resumed"), "43.0 degC on two samples: resumed");
	temp = 100; run(1);
	check(charging(), "10.0 degC: charging");
	temp = 99; run(1);
	check(!charging() && said("at 9.9 degC"), "9.9 degC: paused");
	temp = 119; run(4);
	check(!charging(), "11.9 degC: still paused");
	temp = 120; run(2);
	check(charging(), "12.0 degC on two samples: resumed");
	temp = 62804; run(1);
	check(!charging(), "an all-ones temperature: paused");
	start(); temp = -2731; run(1);
	check(!charging(), "an all-zeros temperature: paused");

	start(); uv = 4400000; run(1);
	check(charging(), "4.400 V: charging");

	test_bootloader();
	test_start();
	test_gauge_missing();
	test_charger_reads();
	test_bite();
	test_plug_in();
	test_raised_current();
	test_over_voltage();
	test_pack_sensor();
	test_input_voltage();
	test_input_readings();
	test_enable_lost();
	test_retries();
	test_after_a_halt();
	test_bad_samples();
	start(); temp = 460; uv = 4500000; run(3); temp = 300; uv = 3900000; run(5);
	check(!charging(), "hot and over-voltage at once: the stop that lasts wins");
	start(); temp = 460; run(1); gauge_err = -EIO; run(3); gauge_err = 0; temp = 300; run(5);
	check(!charging(), "the gauge lost during a temperature pause: stopped until reboot");
	test_handed_over_disabled();
	test_disable_read_back();
	test_aged();
	test_handover_float();
	test_follow();
	test_float_temp();

	start(); regs[Q2CHG_DIE_TEMP_STATUS] = Q2CHG_DIE_TEMP_RST; run(1);
	check(!charging() && regs[Q2CHG_USBIN_ICL_CFG] == 0x0a && said("charger chip too hot"),
	      "the charger chip hot: paused, input limit 500 mA");
	regs[Q2CHG_DIE_TEMP_STATUS] = 0; run(2);
	check(charging() && regs[Q2CHG_USBIN_ICL_CFG] == 0x1e, "... cool on two samples: resumed, the limit back");

	for (i = 0; i < ARRAY_SIZE(changed); i++) {
		start(); regs[changed[i].addr] = changed[i].val; run(1);
		check(!charging() && ka()->halted && said(changed[i].why), changed[i].why);
		run(5);
		check(bitten(), "... and the watchdog no longer fed: it bites");
	}
	start(); regs[Q2CHG_FCC_CFG] = 0x24; fail_write = Q2CHG_CHG_EN_CMD; run(1);
	check(charging(), "a halt whose disable write fails: still charging at first");
	run(5);
	check(!charging(), "... the watchdog's bite then stops it");

	start(); fail_write = Q2CHG_WD_PET; run(6);
	check(!charging() && status("petting failing"), "pets that fail: the bite stops charging");
	start(); shim_scheduled = false; run(5);
	check(!charging(), "the periodic work never runs again: the bite stops charging");

	start(); temp = 460; run(1);
	charger_keepalive_show(&sdev.dev, NULL, buf);
	check(strstr(buf, "mode keepalive\n") && strstr(buf, "temp_0.1C 460\n") && strstr(buf, "state paused\n") &&
	      strstr(buf, "charge_state 7\n") && strstr(buf, "voltage_uV 3900000\n"),
	      "charger_keepalive: the names the monitor reads");
	start(); fail_write = Q2CHG_CHG_EN_CMD; temp = 460; run(1);
	check(ka()->halted && charging(), "46.0 degC and the pause's disable write fails: halted, still charging at first");
	run(5);
	check(!charging() && bitten(), "... the watchdog's bite then stops it");

	start();
	check(quest2_charger_sleep_begin() == -EBUSY, "a suspend with a cable in: refused");
	run(1);
	check(charging(), "... and charging goes on");
	regs[Q2CHG_USBIN_INT_RT_STS] = 0;
	check(!quest2_charger_sleep_begin() && !(regs[Q2CHG_CHG_EN_CMD] & 1) && last_pet == shim_ms,
	      "a suspend without one: charging off, the watchdog just fed");
	run(2);
	check(!(regs[Q2CHG_CHG_EN_CMD] & 1) && !shim_scheduled, "... and off for as long as it lasts");
	quest2_charger_sleep_end(); run(1);
	check((regs[Q2CHG_CHG_EN_CMD] & 1) && !bitten(), "after it, in range: on again");
	quest2_charger_sleep_begin(); temp = 460; quest2_charger_sleep_end(); run(1);
	check(!(regs[Q2CHG_CHG_EN_CMD] & 1), "after it, 46.0 degC: stays off");
	temp = 300; run(2);
	check(regs[Q2CHG_CHG_EN_CMD] & 1, "... on once it is cool");
	quest2_charger_sleep_begin(); quest2_charger_sleep_end();
	fail_write = Q2CHG_CHG_EN_CMD; pet = last_pet; run(1);
	check(ka()->halted && last_pet == pet,
	      "after it, the enable write fails: halted, and the watchdog not fed once more");
	run(5);
	check(bitten(), "... it bites");
	printf("# charger keepalive: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
