// SPDX-License-Identifier: GPL-2.0
/* The USB driver's way to SuperSpeed and back, on a simulated port, plug and PC; see run.sh. */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define __iomem
#define BIT(n) (1u << (n))
#define HZ 100
#define EPROBE_DEFER 517
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define xchg(p, v) __extension__({ __typeof__(*(p)) old_ = *(p); *(p) = (v); old_; })
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define time_before(a, b) time_after(b, a)
#define IS_ERR(p) ((unsigned long)(p) >= (unsigned long)-4095)
#define PTR_ERR(p) ((long)(p))
#define DEFINE_MUTEX(m) int m
#define mutex_lock(m) ((void)(m))
#define mutex_unlock(m) ((void)(m))

static int checks, fails;

#define OK(c) do {								\
	checks++;								\
	if (!(c)) {								\
		fails++;							\
		printf("FAIL line %d: %s\n", __LINE__, #c);			\
	}									\
} while (0)

/* ---- what the driver uses ---- */

enum typec_orientation { TYPEC_ORIENTATION_NONE, TYPEC_ORIENTATION_NORMAL, TYPEC_ORIENTATION_REVERSE };
enum usb_device_speed { USB_SPEED_UNKNOWN, USB_SPEED_HIGH = 3, USB_SPEED_SUPER = 5 };
enum { USB_STATE_NOTATTACHED, USB_STATE_CONFIGURED = 7, USB_STATE_SUSPENDED };
enum { PHY_MODE_USB_DEVICE_SS = 1 };
enum { DWC3_LINK_STATE_U0, DWC3_LINK_STATE_SS_DIS = 4, DWC3_LINK_STATE_RX_DET, DWC3_LINK_STATE_SS_INACT };

struct work_struct { int x; };
struct delayed_work { struct work_struct work; };
struct device { void *platform_data; void *of_node; };
struct phy { int x; };
struct device_node { int x; };
struct spmi_device { int x; };
struct platform_device { struct device dev; };
struct usb_gadget { int state; enum usb_device_speed speed; };
struct dwc3 { struct usb_gadget *gadget; char *regs; };
struct dwc3_platform_data { struct phy *usb3_phy; };
struct clk { int on; };
struct reset_control { int x; };
struct icc_path { int x; };
struct kernel_param { int x; };

#include "state.h"

struct dwc3_qcom {
	struct device *dev;
	char *qscratch_base;
	struct platform_device *dwc3;
	struct clk **clks;
	int num_clocks;
	struct reset_control *resets;
	struct icc_path *icc_path_ddr;
	struct dwc3_qcom_ss ss;
};

#define QSCRATCH_GENERAL_CFG 0x08
#define PIPE_UTMI_CLK_SEL BIT(0)
#define USB_MEMORY_AVG_HS_BW 240
#define USB_MEMORY_PEAK_HS_BW 700
#define USB_MEMORY_AVG_SS_BW 1000
#define USB_MEMORY_PEAK_SS_BW 2500
#define DWC3_DSTS 0xc70c
#define DWC3_GLOBALS_REGS_START 0xc100
#define DWC3_DSTS_USBLNKST(n) (((n) >> 18) & 0xf)

/* ---- the port, the plug and the PC ---- */

static struct {
	/* the world */
	bool plug, reversed, pc, usb2_cable, bad_link, silent, no_pmic, no_phy;
	int fail_ss, fail_hs;		/* probes that will fail */
	int pmic_err;
	/* the port */
	bool bound, ss, utmi, reset, vbus;
	enum typec_orientation lane;
	int bw, restarts, pmic_reads;
	unsigned long up_at;
	bool queued;
} w;

static unsigned long jiffies = -5000;	/* wraps during the test */
static struct clk clk[3];
static struct clk *clks[3] = { &clk[0], &clk[1], &clk[2] };
static struct device glue_dev;
static struct platform_device core_dev;
static struct usb_gadget gadget;
static struct dwc3 dwc = { .gadget = &gadget };
static struct phy ss_phy;
static struct spmi_device pmic;
static struct device_node pmic_np;
static struct dwc3_qcom q;

/* What a PC makes of the port, a second after it came up */
static void world(void)
{
	bool lanes = w.lane == (w.reversed ? TYPEC_ORIENTATION_REVERSE : TYPEC_ORIENTATION_NORMAL);

	if (!w.bound)
		return;
	if (!w.plug || !w.pc || (long)(jiffies - w.up_at) < HZ) {
		/* A dead SuperSpeed link tells nobody */
		if (!w.silent)
			gadget.state = USB_STATE_NOTATTACHED;
		return;
	}
	if (w.ss && lanes && !w.usb2_cable) {
		gadget.state = w.bad_link ? USB_STATE_NOTATTACHED : USB_STATE_CONFIGURED;
		gadget.speed = USB_SPEED_SUPER;
	} else {
		gadget.state = USB_STATE_CONFIGURED;
		gadget.speed = USB_SPEED_HIGH;
	}
}

static u32 readl(const char *a)
{
	if (a == q.qscratch_base + QSCRATCH_GENERAL_CFG)
		return w.utmi;
	OK(a == dwc.regs + DWC3_DSTS - DWC3_GLOBALS_REGS_START);
	OK(w.bound && clk[0].on);
	return (w.silent && (!w.plug || !w.pc) ? DWC3_LINK_STATE_SS_INACT : DWC3_LINK_STATE_U0) << 18;
}

static void device_release_driver(struct device *d) { OK(d == &core_dev.dev); w.bound = false; }
static int device_attach(struct device *d)
{
	struct dwc3_platform_data *p = d->platform_data;

	OK(d == &core_dev.dev && !w.bound && w.reset && w.vbus && clk[0].on && clk[1].on && clk[2].on);
	w.ss = p && p->usb3_phy;
	OK(w.ss == !w.utmi);
	OK(w.bw == (w.ss ? USB_MEMORY_PEAK_SS_BW : USB_MEMORY_PEAK_HS_BW));
	w.reset = false;
	w.restarts++;
	if (w.ss ? w.fail_ss && w.fail_ss-- : w.fail_hs && w.fail_hs--)
		return 0;
	w.bound = true;
	w.up_at = jiffies;
	gadget.state = USB_STATE_NOTATTACHED;
	return 1;
}
static void device_lock(struct device *d) { }
static void device_unlock(struct device *d) { }
static void *platform_get_drvdata(struct platform_device *p) { return w.bound ? &dwc : NULL; }
static int clk_prepare_enable(struct clk *c) { OK(!c->on); c->on++; return 0; }
static void clk_disable_unprepare(struct clk *c) { OK(c->on == 1 && !w.bound); c->on--; }
static int reset_control_assert(struct reset_control *r) { OK(!clk[0].on && !clk[1].on && !clk[2].on); return 0; }
static int reset_control_deassert(struct reset_control *r)
{
	w.reset = true;
	w.utmi = false;
	w.vbus = false;
	return 0;
}
static void usleep_range(int a, int b) { }
static void ndelay(int a) { }
static int icc_set_bw(struct icc_path *p, int avg, int peak) { w.bw = peak; return 0; }
static void dwc3_qcom_select_utmi_clk(struct dwc3_qcom *p) { w.utmi = true; }
static void dwc3_qcom_select_pipe_clk(struct dwc3_qcom *p) { w.utmi = false; }
static void dwc3_qcom_vbus_override_enable(struct dwc3_qcom *p, bool on) { w.vbus = on; }
static struct spmi_device *spmi_find_device_by_of_node(struct device_node *n) { return w.no_pmic ? NULL : &pmic; }
/* The only access to the PMIC there is: a write would not build */
static int spmi_ext_register_readl(struct spmi_device *s, u16 addr, u8 *val, size_t len)
{
	OK(s == &pmic && addr == 0x150b && len == 1);
	w.pmic_reads++;
	*val = w.plug ? 1 | (w.reversed ? 2 : 0) : 2;
	return w.pmic_err;
}
static int phy_set_mode_ext(struct phy *p, int mode, int submode)
{
	OK(p == &ss_phy && mode == PHY_MODE_USB_DEVICE_SS && !w.ss);
	w.lane = submode;
	return 0;
}
static struct phy *devm_of_phy_get(struct device *d, void *np, const char *name)
{
	return w.no_phy ? (struct phy *)(long)-EPROBE_DEFER : &ss_phy;
}
static const char *usb_speed_string(enum usb_device_speed s) { return ""; }
#define system_freezable_wq NULL
#define queue_delayed_work(wq, wk, t) (w.queued = true)
#define mod_delayed_work(wq, wk, t) (w.queued = true)
#define dev_err_once(d, ...) ((void)(d))

static char last[64];
#define dev_info(d, f, ...) snprintf(last, sizeof(last), f, ##__VA_ARGS__)
#define dev_err(d, f, ...) do { char s_[128]; (void)(d); snprintf(s_, sizeof(s_), f, ##__VA_ARGS__); } while (0)
#define dev_warn dev_err
static int kstrtouint(const char *s, int base, unsigned int *v) { *v = strtoul(s, NULL, base); return 0; }

#pragma GCC diagnostic ignored "-Wformat-truncation"
#include "glue.h"

/* ---- the test ---- */

static void run(int secs)
{
	while (secs--) {
		jiffies += HZ;
		world();
		if (w.queued) {
			w.queued = false;
			dwc3_qcom_ss_work(&q.ss.work.work);
		}
	}
}

/* A port at high speed as after the boot, a PC on it, and the parameter from the command line */
static void boot(const char *param)
{
	memset(&w, 0, sizeof(w));
	memset(&q, 0, sizeof(q));
	w.plug = w.pc = w.bound = w.utmi = true;
	w.up_at = jiffies;
	w.lane = TYPEC_ORIENTATION_NORMAL;
	clk[0].on = clk[1].on = clk[2].on = 1;
	dwc.regs = (char *)0x1000000;
	q.qscratch_base = (char *)0x2000000;
	q.dev = &glue_dev;
	q.dwc3 = &core_dev;
	q.clks = clks;
	q.num_clocks = 3;
	q.ss.pmic_np = &pmic_np;
	q.ss.typec_status = 0x150b;
	dwc3_qcom_ss_port = &q;
	oqvr_superspeed = 0;
	last[0] = 0;
	if (param)
		OK(dwc3_qcom_ss_set(param, NULL) == 0);
	world();
}

#define AT_SS (w.bound && w.ss && gadget.state == USB_STATE_CONFIGURED && gadget.speed == USB_SPEED_SUPER)
#define AT_HS (w.bound && !w.ss && w.utmi && gadget.state == USB_STATE_CONFIGURED && gadget.speed == USB_SPEED_HIGH)

int main(void)
{
	int n;

	/* Off: nothing runs, nothing is read */
	boot(NULL);
	run(100);
	OK(AT_HS && !w.restarts && !w.pmic_reads && !w.queued);

	/* On, the plug either way round */
	for (n = 0; n < 2; n++) {
		boot("1");
		w.reversed = n;
		run(20);
		OK(AT_SS && w.restarts == 1);
		run(5000);
		OK(AT_SS && w.restarts == 1);

		/* Turned faster than anything noticed the gap */
		w.reversed = !n;
		run(3);
		OK(strstr(last, "turned") && w.restarts == 2);
		run(20);
		OK(AT_SS && w.restarts == 3);

		/* Out: high speed at once, and SuperSpeed again after the plug is back */
		w.plug = false;
		run(5);
		OK(!w.ss && w.bound && w.restarts == 4 && strstr(last, "plug is out"));
		run(500);
		OK(w.restarts == 4);
		w.plug = true;
		run(20);
		OK(AT_SS && w.restarts == 5);

		/* Switched off by hand, and nothing left running */
		OK(dwc3_qcom_ss_set("0", NULL) == 0);
		run(5);
		OK(AT_HS && !w.queued && strstr(last, "switched off"));
	}

	/* No PC: never tried */
	boot("1");
	w.pc = false;
	run(1000);
	OK(!w.restarts && !w.ss);

	/* A cable or port without SuperSpeed: the gadget comes up at high speed and is left alone */
	boot("1");
	w.usb2_cable = true;
	run(1000);
	OK(w.restarts == 1 && w.bound && gadget.state == USB_STATE_CONFIGURED && gadget.speed == USB_SPEED_HIGH);

	/* It trains but no PC takes it: back, and once only until the plug has been out */
	boot("1");
	w.bad_link = true;
	run(20);
	OK(AT_HS && w.restarts == 2 && strstr(last, "no link"));
	run(5000);
	OK(AT_HS && w.restarts == 2);
	w.bad_link = false;
	w.plug = false;
	run(3);
	w.plug = true;
	run(20);
	OK(AT_SS);

	/* The PC goes away and comes back, with and without an event from the link */
	for (n = 0; n < 2; n++) {
		boot("1");
		w.silent = n;
		run(200);
		OK(AT_SS);
		w.pc = false;
		run(15);
		OK(!w.ss && w.bound && w.restarts == 2);
		w.silent = false;
		run(100);
		w.pc = true;
		run(20);
		OK(AT_SS && w.restarts == 3);
	}

	/* A link that drops soon after it came up doesn't go round in circles */
	boot("1");
	run(20);
	OK(AT_SS);
	w.bad_link = true;
	run(1000);
	OK(AT_HS && w.restarts == 2);

	/* The controller or its PHY doesn't start at SuperSpeed: high speed in the same step */
	boot("1");
	w.fail_ss = 1;
	run(20);
	OK(AT_HS && w.restarts == 2);
	run(1000);
	OK(w.restarts == 2);

	/* And if high speed fails as well, again and again until it is there, also with the parameter at 0 */
	boot("1");
	w.fail_ss = 1;
	w.fail_hs = 7;
	run(4);
	OK(!w.bound);
	OK(dwc3_qcom_ss_set("0", NULL) == 0);
	run(20);
	OK(AT_HS && w.restarts == 9 && !w.queued);

	/* For a time: back for good, whatever the plug does, until it is set again */
	boot("60");
	run(20);
	OK(AT_SS);
	run(60);
	OK(AT_HS && !w.queued && strstr(last, "time given"));
	w.plug = false;
	run(5);
	w.plug = true;
	run(100);
	OK(AT_HS && w.restarts == 2);
	OK(dwc3_qcom_ss_set("60", NULL) == 0);
	run(20);
	OK(AT_SS && w.restarts == 3);

	/* The time also runs out while the plug is out */
	w.plug = false;
	run(100);
	w.plug = true;
	run(100);
	OK(AT_HS && w.restarts == 4);

	/* The plug can't be read, before and during */
	boot("1");
	w.pmic_err = -EIO;
	run(100);
	OK(AT_HS && !w.restarts);
	w.pmic_err = 0;
	run(20);
	OK(AT_SS);
	w.pmic_err = -EIO;
	run(100);
	OK(AT_HS && w.restarts == 2);

	/* The PMIC or the PHY comes late, or never */
	boot("1");
	w.no_pmic = true;
	run(50);
	OK(AT_HS && !w.restarts);
	w.no_pmic = false;
	w.no_phy = true;
	run(50);
	OK(AT_HS && !w.restarts);
	w.no_phy = false;
	run(20);
	OK(AT_SS);

	/* More than a day is refused */
	OK(dwc3_qcom_ss_set("86401", NULL) == -EINVAL);

	printf("superspeed: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
