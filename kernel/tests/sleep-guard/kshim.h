/* SPDX-License-Identifier: GPL-2.0 */
/* Userspace stand-ins for what the Quest 2 sleep guard and its KUnit cases use of the kernel. The clocks, the RTC, the
 * gauge, the CPUs' idle states and the charger are the simulated ones of sim.c. */
#ifndef KSHIM_H
#define KSHIM_H
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define EPROBE_DEFER 517

typedef uint64_t u64;
typedef int64_t s64;
typedef int64_t time64_t;
typedef int64_t ktime_t;	/* ns */
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define BIT(n) (1UL << (n))
#define BIT_ULL(n) (1ULL << (n))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define MSEC_PER_SEC 1000L
#define MODULE_DESCRIPTION(s)
#define MODULE_LICENSE(s)
#define __init
#define pr_warn(...) sim_log(__VA_ARGS__)
#define pr_err(...) sim_log(__VA_ARGS__)
#define dev_info(dev, ...) sim_log(__VA_ARGS__)
#define dev_err(dev, ...) sim_log(__VA_ARGS__)
#define dev_err_probe(dev, err, ...) (sim_log(__VA_ARGS__), (err))
void sim_log(const char *fmt, ...);
static inline bool of_machine_is_compatible(const char *c) { return !strcmp(c, "oculus,hollywood"); }

/* Locks: one thread, so only the balance is checked */
struct mutex { int held; };
#define __MUTEX_INITIALIZER(n) { 0 }
void mutex_lock(struct mutex *m);
void mutex_unlock(struct mutex *m);
bool mutex_trylock(struct mutex *m);
struct completion { bool done; };
#define init_completion(c) ((c)->done = false)
#define reinit_completion(c) ((c)->done = false)
#define complete(c) ((c)->done = true)
#define msecs_to_jiffies(ms) (ms)
long wait_for_completion_timeout(struct completion *c, long ms);

/* Clocks */
ktime_t ktime_get(void);
ktime_t ktime_get_boottime(void);
#define ktime_to_ms(t) ((s64)((t) / 1000000))
#define ktime_set(s, ns) ((ktime_t)(s) * 1000000000 + (ns))

/* Devices */
struct device_node { int id; };
struct device { struct device_node *of_node; };
struct platform_device { struct device dev; };
struct of_device_id { const char *compatible; };
struct attribute { const char *name; };
struct device_attribute {
	struct attribute attr;
	ssize_t (*show)(struct device *, struct device_attribute *, char *);
	ssize_t (*store)(struct device *, struct device_attribute *, const char *, size_t);
};
#define DEVICE_ATTR_ADMIN_RW(n) struct device_attribute dev_attr_##n = { { #n }, n##_show, n##_store }
#define DEVICE_ATTR_ADMIN_RO(n) struct device_attribute dev_attr_##n = { { #n }, n##_show, NULL }
#define DEVICE_ATTR_WO(n) struct device_attribute dev_attr_##n = { { #n }, NULL, n##_store }
#define ATTRIBUTE_GROUPS(n) extern int kshim_unused
#define q2sg_groups q2sg_attrs
struct dev_pm_ops { int (*suspend_noirq)(struct device *); int (*resume_noirq)(struct device *); };
#define NOIRQ_SYSTEM_SLEEP_PM_OPS(s, r) .suspend_noirq = s, .resume_noirq = r
#define pm_sleep_ptr(p) (p)
struct platform_driver {
	int (*probe)(struct platform_device *);
	struct { const char *name; const struct of_device_id *of_match_table; const struct dev_pm_ops *pm;
		 struct attribute **dev_groups; bool suppress_bind_attrs; } driver;
};
#define builtin_platform_driver(d) struct platform_driver *sim_driver = &(d)
#define core_initcall(f) int (*sim_early_init)(void) = f
struct device_node *of_parse_phandle(struct device_node *np, const char *name, int i);
#define of_node_put(n) ((void)(n))
bool device_may_wakeup(struct device *dev);
int sysfs_emit(char *buf, const char *fmt, ...);
static inline int kstrtobool(const char *s, bool *v)
{
	if (*s != '0' && *s != '1')
		return -EINVAL;
	*v = *s == '1';
	return 0;
}
static inline int kstrtouint(const char *s, int base, unsigned int *v)
{
	char *e;
	unsigned long x = strtoul(s, &e, base);

	if (e == s || (*e && *e != '\n') || *s == '-')
		return -EINVAL;
	if (x > UINT_MAX)
		return -ERANGE;
	*v = x;
	return 0;
}

/* The suspend core */
#define PM_HIBERNATION_PREPARE 1
#define PM_SUSPEND_PREPARE 3
#define PM_POST_SUSPEND 4
#define PM_RESTORE_PREPARE 5
#define PM_SUSPEND_ON 0
#define PM_SUSPEND_TO_IDLE 1
#define PM_SUSPEND_MEM 3
extern int pm_suspend_target_state;
struct notifier_block { int (*notifier_call)(struct notifier_block *, unsigned long, void *); int priority; };
int register_pm_notifier(struct notifier_block *nb);
#define notifier_from_errno(e) (e)

#define min(a, b) ((a) < (b) ? (a) : (b))

/* The freezer's time limit */
extern unsigned int freeze_timeout_msecs;

/* cpuidle */
#define NR_CPUS 8
#define CPUIDLE_STATE_MAX 10
#define CPUIDLE_STATE_DISABLED_BY_USER BIT(0)
#define CPUIDLE_STATE_DISABLED_BY_DRIVER BIT(1)
struct cpuidle_device { unsigned int enabled:1; struct { unsigned long long disable; } states_usage[CPUIDLE_STATE_MAX]; };
struct cpuidle_driver { int state_count; struct { int (*enter_s2idle)(void); } states[CPUIDLE_STATE_MAX]; };
extern struct cpuidle_device *cpuidle_devices[NR_CPUS];
#define per_cpu(v, c) (v[c])
#define for_each_online_cpu(c) for ((c) = 0; (c) < NR_CPUS; (c)++)
#define for_each_possible_cpu(c) for_each_online_cpu(c)
struct cpuidle_driver *cpuidle_get_cpu_driver(struct cpuidle_device *dev);

/* The gauge */
enum { POWER_SUPPLY_PROP_TEMP, POWER_SUPPLY_PROP_VOLTAGE_NOW, POWER_SUPPLY_PROP_CAPACITY };
union power_supply_propval { int intval; };
struct power_supply { int id; };
struct power_supply *power_supply_get_by_name(const char *name);
int power_supply_get_property(struct power_supply *p, int prop, union power_supply_propval *v);

/* The RTC: seconds only */
struct rtc_time { time64_t t; };
struct rtc_wkalrm { unsigned char enabled; struct rtc_time time; };
#define rtc_tm_to_time64(tm) ((tm)->t)
struct rtc_class_ops { int (*read_alarm)(struct device *, struct rtc_wkalrm *); };
struct rtc_device { struct { struct device *parent; } dev; struct mutex ops_lock; const struct rtc_class_ops *ops; };
struct rtc_timer { void (*func)(struct rtc_device *); };
struct rtc_device *rtc_class_open(const char *name);
#define rtc_class_close(r) ((void)(r))
int rtc_read_time(struct rtc_device *r, struct rtc_time *tm);
void rtc_timer_init(struct rtc_timer *t, void (*f)(struct rtc_device *), struct rtc_device *r);
int rtc_timer_start(struct rtc_device *r, struct rtc_timer *t, ktime_t expires, ktime_t period);
void rtc_timer_cancel(struct rtc_device *r, struct rtc_timer *t);

/* KUnit */
struct kunit { const char *name; int failed; };
extern unsigned long kshim_checks;
#define KSHIM_CHECK(test, cond, fmt, ...) do {					\
	kshim_checks++;								\
	if (!(cond)) {								\
		(test)->failed = 1;						\
		fprintf(stderr, "  FAIL %s:%d: %s " fmt "\n", __FILE__,	\
			__LINE__, #cond, ##__VA_ARGS__);			\
	}									\
} while (0)
#define KSHIM_CMP(t, a, op, b) KSHIM_CHECK(t, (long long)(a) op (long long)(b), "(%lld vs %lld)", \
					   (long long)(a), (long long)(b))
#define KUNIT_EXPECT_TRUE(t, c) KSHIM_CHECK(t, (c), "")
#define KUNIT_EXPECT_FALSE(t, c) KSHIM_CHECK(t, !(c), "")
#define KUNIT_EXPECT_NULL(t, p) KSHIM_CHECK(t, (p) == NULL, "")
#define KUNIT_EXPECT_NOT_NULL(t, p) KSHIM_CHECK(t, (p) != NULL, "")
#define KUNIT_EXPECT_EQ(t, a, b) KSHIM_CMP(t, a, ==, b)
#define KUNIT_EXPECT_LE(t, a, b) KSHIM_CMP(t, a, <=, b)
#define KUNIT_EXPECT_LT(t, a, b) KSHIM_CMP(t, a, <, b)
#define KUNIT_EXPECT_GE(t, a, b) KSHIM_CMP(t, a, >=, b)
struct kunit_case { void (*run)(struct kunit *); const char *name; };
#define KUNIT_CASE(f) { .run = f, .name = #f }
struct kunit_suite { const char *name; struct kunit_case *test_cases; };
#define kunit_test_suite(s) struct kunit_suite *kshim_suite = &(s)
#endif
