// SPDX-License-Identifier: GPL-2.0
/*
 * The video codec's start in the probe, against a simulated core. The functions under test are the kernel's own
 * (run.sh). The simulation checks at each step that the hardware allows it: an image is loaded and started only with
 * none running, registers are reached only with power, the interrupt is off while the power is, and a second start
 * finds what the first one found.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

typedef uint64_t phys_addr_t;
struct device { void *of_node; };
struct mutex { int held; };
struct completion { int n; };
struct delayed_work { bool queued; };
enum { CORE_UNINIT, CORE_INIT };
enum { HFI_ERR_NONE };
#define VENUS_PAS_ID 9
#define TIMEOUT 1000
#define CONFIG_QCOM_MDT_LOADER 1
#define IS_ENABLED(x) x
#define EPROBE_DEFER 517

struct venus_core;
struct hfi_ops { int (*core_init)(struct venus_core *core); int (*core_deinit)(struct venus_core *core); };
struct venus_resources { const char *fwname; unsigned int cp_start, cp_size, cp_nonpixel_start, cp_nonpixel_size; };
struct venus_core {
	struct device *dev;
	struct mutex lock;
	struct completion done;
	struct delayed_work work;
	const struct hfi_ops *ops;
	const struct venus_resources *res;
	unsigned long sys_error;
	int state, error, irq;
	bool use_tz;
	struct { size_t mem_size; phys_addr_t mem_phys; } fw;
};

/* What the firmware does at each start */
enum answer { ANSWERS, LATE, SILENT, REFUSES, SYS_ERROR, RECOVERED };
static struct {
	enum answer answer[4];
	int load_fails, shutdown_ret, suspend_ret, resume_ret;
	int loads, starts, shutdowns, cycles, logs, irq_off, usage, waiting;
	bool image, power, booted, queues_clean;
} s;
static int fails;
static const char *name;

static void ck(bool ok, const char *what)
{
	if (!ok) {
		printf("not ok %s: %s\n", name, what);
		fails++;
	}
}

static void __attribute__((format(printf, 2, 3))) dev_err(struct device *d, const char *f, ...) { s.logs++; }
#define dev_warn dev_err
#define dev_info dev_err

static void mutex_lock(struct mutex *m) { ck(!m->held, "lock taken twice"); m->held = 1; }
static void mutex_unlock(struct mutex *m) { ck(m->held, "lock not held"); m->held = 0; }
static void reinit_completion(struct completion *c) { c->n = 0; }
static bool try_wait_for_completion(struct completion *c) { return c->n ? c->n-- : 0; }
static bool test_and_clear_bit(int n, unsigned long *p) { bool r = *p & (1UL << n); *p &= ~(1UL << n); return r; }

static struct venus_core core;

/* The interrupt's thread */
static void thread_runs(void)
{
	enum answer a = s.answer[s.starts - 1];

	if (!s.waiting)
		return;
	ck(!core.lock.held || a == ANSWERS || a == REFUSES, "a thread that may need the lock is waited for with it held");
	s.waiting = 0;
	if (a == SYS_ERROR || a == RECOVERED) {
		core.sys_error = 1;
		s.irq_off++;
		core.work.queued = true;
		return;
	}
	core.error = a == REFUSES ? 5 : HFI_ERR_NONE;
	core.done.n++;
}

static bool wait_for_completion_timeout(struct completion *c, int t)
{
	enum answer a = s.answer[s.starts - 1];

	ck(core.lock.held, "waits without the lock");
	ck(!s.irq_off, "waits with the interrupt off");
	s.waiting = a != SILENT;
	if (a == ANSWERS || a == REFUSES)
		thread_runs();
	return try_wait_for_completion(c);
}

static void synchronize_irq(int irq) { thread_runs(); }
static void disable_irq(int irq) { ck(!core.lock.held, "disable_irq with the lock held"); thread_runs(); s.irq_off++; }
static void enable_irq(int irq) { ck(s.irq_off == 1 && s.power, "interrupt on without power or unbalanced"); s.irq_off--; }

static void cancel_delayed_work_sync(struct delayed_work *w)
{
	ck(!core.lock.held, "cancel with the lock held");
	/* RECOVERED: the work had started, and ended with the core up */
	if (w->queued && s.answer[s.starts - 1] == RECOVERED) {
		core.sys_error = 0;
		s.irq_off--;
		core.state = CORE_INIT;
	}
	w->queued = false;
}

static void venus_hfi_log_no_answer(struct venus_core *c) { ck(s.power && s.image, "registers read without power"); s.logs++; }

static int venus_load_fw(struct venus_core *c, const char *f, phys_addr_t *p, size_t *n)
{
	*p = 0x1000;
	*n = 0x500000;
	s.loads++;
	ck(s.power, "load without power");
	if (s.load_fails) {
		int r = s.load_fails;

		if (r != -ENOENT)
			s.load_fails = 0;
		return r;
	}
	ck(!s.image, "image written over a running one");
	return 0;
}

static bool qcom_scm_is_available(void) { return true; }
static int of_property_read_string_index(void *n, const char *p, int i, const char **o) { return -EINVAL; }

static int qcom_scm_pas_auth_and_reset(int id)
{
	ck(s.power, "start without power");
	s.starts++;
	s.image = true;
	return 0;
}

static int qcom_scm_pas_shutdown(int id)
{
	ck(s.power, "shutdown without power");
	s.shutdowns++;
	if (s.shutdown_ret)
		return s.shutdown_ret;
	s.image = false;
	return 0;
}

static int venus_boot_no_tz(struct venus_core *c, phys_addr_t p, size_t n) { return -ENODEV; }
static int qcom_scm_mem_protect_video_var(int a, int b, int c, int d) { return 0; }
static int venus_shutdown(struct venus_core *c) { return qcom_scm_pas_shutdown(VENUS_PAS_ID); }
static int venus_firmware_cfg(struct venus_core *c) { return 0; }

static int hfi_core_resume(struct venus_core *c, bool force)
{
	ck(s.power && s.image && !s.booted, "core booted twice or without power");
	s.booted = true;
	return 0;
}

static int core_init(struct venus_core *c)
{
	ck(s.booted && s.queues_clean, "first command to a core or queues in use");
	s.queues_clean = false;
	return 0;
}

static int core_deinit(struct venus_core *c)
{
	ck(s.irq_off, "deinit with the interrupt on");
	s.booted = false;
	return 0;
}

static void hfi_reinit(struct venus_core *c) { ck(!s.image, "queues reset under a running image"); s.queues_clean = true; }

static int pm_runtime_put_sync(struct device *d)
{
	ck(s.irq_off && !s.image, "power off with the interrupt on or an image running");
	s.usage--;
	if (s.suspend_ret)
		return s.suspend_ret;
	s.power = false;
	s.cycles++;
	return 0;
}

static int pm_runtime_get_sync(struct device *d)
{
	s.usage++;
	if (s.resume_ret)
		return s.resume_ret;
	s.power = true;
	return 0;
}

static void pm_runtime_get_noresume(struct device *d) { s.usage++; }

#include "code.h"

static const struct hfi_ops ops = { core_init, core_deinit };
static const struct venus_resources res = { "fw" };
static struct device dev;

static int start(const char *n, enum answer a, enum answer b)
{
	name = n;
	core = (struct venus_core){ .dev = &dev, .ops = &ops, .res = &res, .use_tz = true };
	s.answer[0] = a;
	s.answer[1] = b;
	s.power = s.queues_clean = true;
	s.usage = 1;
	return venus_start(&core);
}

/* The state that the probe's own failure path expects, and frees */
static void ended(int ret, int want, int starts, int shutdowns)
{
	ck(ret == want, "result");
	ck(s.starts == starts, "number of starts");
	ck(s.shutdowns == shutdowns, "number of shutdowns");
	ck(s.usage == 1, "runtime PM usage count");
	ck(!core.lock.held && !core.work.queued, "lock or recovery work left");
	if (ret) {
		ck(!s.image || s.shutdown_ret, "image left running");
		ck(core.state == CORE_UNINIT, "state after a failure");
	} else {
		ck(core.state == CORE_INIT && s.image && s.power && !s.irq_off && !core.sys_error, "state after a success");
	}
	printf("%s %s: %d after %d start(s)\n", fails ? "--" : "ok", name, ret, s.starts);
	memset(&s, 0, sizeof(s));
}

int main(void)
{
	int r;

	r = start("answers", ANSWERS, SILENT);
	ck(!s.logs && s.loads == 1 && !s.cycles, "a good start does or logs something else");
	ended(r, 0, 1, 0);

	r = start("late answer", LATE, SILENT);
	ck(!s.cycles, "restarted in spite of the answer");
	ended(r, 0, 1, 0);

	r = start("silent once", SILENT, ANSWERS);
	ck(s.cycles == 1, "power not cycled");
	ended(r, 0, 2, 1);

	ended(start("silent, then late", SILENT, LATE), 0, 2, 1);
	ended(start("silent twice", SILENT, SILENT), -ETIMEDOUT, 2, 2);
	ended(start("answers with an error", REFUSES, ANSWERS), -EIO, 1, 1);
	ended(start("silent, then an error", SILENT, REFUSES), -EIO, 2, 2);
	ended(start("system error once", SYS_ERROR, ANSWERS), 0, 2, 1);
	ended(start("system error twice", SYS_ERROR, SYS_ERROR), -ETIMEDOUT, 2, 2);
	ended(start("recovered by the work", RECOVERED, SILENT), 0, 1, 0);

	s.load_fails = -EPERM;		/* the previous OS's image: venus_boot() has used the second try */
	r = start("resident image, then answers", ANSWERS, SILENT);
	ck(s.loads == 2, "number of loads");
	ended(r, 0, 1, 1);
	s.load_fails = -EPERM;
	r = start("resident image, then silent", SILENT, ANSWERS);
	ck(s.loads == 2, "number of loads");
	ended(r, -ETIMEDOUT, 1, 2);
	s.load_fails = -ENOENT;
	r = start("no firmware file", ANSWERS, ANSWERS);
	ck(s.loads == 1, "number of loads");
	ended(r, -ENOENT, 0, 0);

	s.shutdown_ret = -EINVAL;
	ended(start("silent, can't be shut down", SILENT, ANSWERS), -ETIMEDOUT, 1, 1);
	s.suspend_ret = -EAGAIN;
	ended(start("silent, power off fails", SILENT, ANSWERS), -ETIMEDOUT, 1, 1);
	s.resume_ret = -EIO;
	ended(start("silent, power on fails", SILENT, ANSWERS), -ETIMEDOUT, 1, 1);

	printf("# %d failed\n", fails);
	return fails != 0;
}
