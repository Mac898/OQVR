// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host test of unwind.h: for a stop at each point of the launch, what is
 * started again and in which order. The calls are recorded, one letter each:
 * U gadget resume, G GPU, D /data thawed, M syncboss MCU, T userspace thawed.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

struct device { char who; };
static char log_[16];
static int fails, checks;

static char line[200];
#define pr_emerg(...) snprintf(line, sizeof(line), __VA_ARGS__)
#include "unwind.h"

static void rec(char c)
{
	size_t n = strlen(log_);

	if (n < sizeof(log_) - 1)
		log_[n] = c;
}

static bool lpm;
static int usb_resume(void *dwc) { rec(*(char *)dwc); return -5; }
static bool usb_clocks_off(void *dwc) { (void)dwc; return lpm; }
static int dev_resume(struct device *d) { rec(d->who); return d->who == 'G' ? 7 : 0; }
static void thaw_data(void) { rec('D'); }
static void thaw_users(void) { rec('T'); }

static char usb = 'U';
static struct device gpu = { 'G' }, mcu = { 'M' };

/* What a launch records up to a stop: froze, GPU, MCU, gadget. */
static struct qkx_undo upto(bool f, bool g, bool m, bool u)
{
	struct qkx_undo x = { 0 };

	if (f)
		x.thaw_users = thaw_users;
	if (g)
		x.gpu_resume = dev_resume, x.gpu = &gpu;
	if (m)
		x.mcu_resume = dev_resume, x.mcu = &mcu;
	if (u)
		x.usb_resume = usb_resume, x.usb_clocks_off = usb_clocks_off, x.usb = &usb;
	return x;
}

static void expect(struct qkx_undo x, const char *want, int want_ret, const char *what)
{
	int ret;

	checks++;
	memset(log_, 0, sizeof(log_));
	ret = qkx_undo_all(&x, thaw_data);
	if (strcmp(log_, want) || ret != want_ret) {
		fails++;
		printf("FAIL %s: %s (%d), expected %s (%d)\n", what, log_, ret, want, want_ret);
	}
	/* a second pass restarts nothing (thaw_data copes with that itself) */
	checks++;
	memset(log_, 0, sizeof(log_));
	if (qkx_undo_all(&x, thaw_data) || strcmp(log_, "D")) {
		fails++;
		printf("FAIL %s: a second pass did %s\n", what, log_);
	}
}

int main(void)
{
	expect(upto(false, false, false, false), "D", 0, "before the freeze");
	expect(upto(true, false, false, false), "DT", 0, "handoff refused");
	expect(upto(true, true, false, false), "GDT", 7, "GPU or MCU suspend failed");
	/* the bypass refused with the controller already in low power: the
	 * gadget was never suspended, its registers are not touched */
	expect(upto(true, true, true, false), "GDMT", 7, "refused, gadget never suspended");
	expect(upto(true, true, true, true), "UGDMT", 7, "refused, gadget suspended");
	lpm = true;
	expect(upto(true, true, true, true), "GDMT", 7, "refused, gadget in low power since");
	printf("%d/%d passed\n", checks - fails, checks);
	return fails != 0;
}
