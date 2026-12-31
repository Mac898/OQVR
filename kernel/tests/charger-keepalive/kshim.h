/* SPDX-License-Identifier: GPL-2.0 */
/* Userspace stand-ins for the kernel facilities the whole charger driver uses; test.c holds the simulated PMIC. */
#ifndef KSHIM_H
#define KSHIM_H
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;

#define EPROBE_DEFER 517
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define BIT(n) (1u << (n))
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define smp_store_mb(x, v) ((x) = (v))
#define xchg(p, v) ({ __typeof__(*(p)) o_ = *(p); *(p) = (v); o_; })
#define IS_REACHABLE(x) 1
#define IS_ERR(p) ((unsigned long)(p) >= (unsigned long)-4095)
#define PTR_ERR(p) ((long)(p))
#define PTR_ERR_OR_ZERO(p) (IS_ERR(p) ? (int)PTR_ERR(p) : 0)
#define GFP_KERNEL 0
#define MSEC_PER_SEC 1000L
#define NSEC_PER_MSEC 1000000L
#define scnprintf snprintf
#define MODULE_DEVICE_TABLE(a, b)
#define MODULE_DESCRIPTION(s)
#define MODULE_LICENSE(s)

struct device { void *drvdata; };
struct spmi_device { struct device dev; };
#define to_spmi_device(d) container_of(d, struct spmi_device, dev)
struct attribute { const char *name; };
struct device_attribute {
	struct attribute attr;
	ssize_t (*show)(struct device *dev, struct device_attribute *attr, char *buf);
};
#define DEVICE_ATTR_ADMIN_RO(n) struct device_attribute dev_attr_##n = { { #n }, n##_show }
#define ATTRIBUTE_GROUPS(n) static struct attribute **n##_groups[] = { n##_attrs, NULL }
struct of_device_id { const char *compatible; };
struct spmi_driver {
	int (*probe)(struct spmi_device *sdev);
	struct { const char *name; const struct of_device_id *of_match_table; struct attribute ***dev_groups; } driver;
};
#define module_spmi_driver(d) struct spmi_driver *shim_driver = &(d)
#define dev_get_drvdata(d) ((d)->drvdata)
#define dev_set_drvdata(d, v) ((d)->drvdata = (v))
void shim_log(const char *fmt, ...);
#define dev_info(d, ...) ((void)(d), shim_log(__VA_ARGS__))
#define dev_warn dev_info
#define dev_err dev_info
#define dev_err_probe(d, e, ...) (dev_info(d, __VA_ARGS__), (e))
ssize_t shim_emit(char *buf, size_t at, const char *fmt, ...);
#define sysfs_emit(b, ...) shim_emit(b, 0, __VA_ARGS__)
#define sysfs_emit_at(b, at, ...) shim_emit(b, at, __VA_ARGS__)
void *shim_alloc(size_t n);
#define devm_kzalloc(d, n, f) ((void)(d), shim_alloc(n))
#define devm_add_action_or_reset(d, f, p) ((void)(d), (void)(f), (void)(p), 0)
bool device_property_read_bool(struct device *dev, const char *name);
int device_property_read_u32(struct device *dev, const char *name, u32 *v);

int spmi_ext_register_readl(struct spmi_device *s, u16 addr, u8 *val, size_t n);
int spmi_ext_register_writel(struct spmi_device *s, u16 addr, const u8 *val, size_t n);

struct power_supply { int unused; };
union power_supply_propval { int intval; };
enum { POWER_SUPPLY_PROP_TEMP, POWER_SUPPLY_PROP_VOLTAGE_NOW, POWER_SUPPLY_PROP_CYCLE_COUNT };
struct power_supply *power_supply_get_by_name(const char *name);
#define power_supply_put(p) ((void)(p))
int power_supply_get_property(struct power_supply *p, int psp, union power_supply_propval *v);

/* One thread, so a lock only has to be taken and given back in turn */
struct mutex { int held; };
#define DEFINE_MUTEX(m) struct mutex m
#define mutex_lock(m) ((m)->held++ ? abort() : (void)0)
#define mutex_unlock(m) (--(m)->held ? abort() : (void)0)

struct work_struct { int unused; };
struct delayed_work { struct work_struct work; };
extern bool shim_scheduled;
#define INIT_DELAYED_WORK(w, f) ((void)(w), (void)(f))
#define schedule_delayed_work(w, t) ((void)(w), (void)(t), shim_scheduled = true)
#define mod_delayed_work(q, w, t) ((void)(w), shim_scheduled = true)
#define cancel_delayed_work_sync(w) ((void)(w), shim_scheduled = false)
#define msecs_to_jiffies(m) (m)
void shim_sleep(unsigned int ms);
#define msleep(m) shim_sleep(m)
extern u64 shim_ms;
#define ktime_get_boottime() ((s64)(shim_ms * NSEC_PER_MSEC))

struct notifier_block { int (*notifier_call)(struct notifier_block *nb, unsigned long ev, void *data); };
#define NOTIFY_OK 1

/* The ADC of the pack resistor, the input voltage and current: a node for each if the test asks for one, and what it reads */
struct fwnode_handle;
struct iio_channel;
struct regmap;
struct regmap_range { int a, b; };
#define regmap_reg_range(x, y) { x, y }
struct regmap_access_table { const struct regmap_range *yes_ranges; unsigned int n_yes_ranges; };
struct regmap_config {
	int reg_bits, val_bits, max_register;
	const struct regmap_access_table *wr_table, *rd_table;
};
#define fwnode_handle_put(n) ((void)(n))
struct fwnode_handle *device_get_named_child_node(struct device *dev, const char *name);
#define devm_regmap_init_spmi_ext(s, c) ((void)(c), (struct regmap *)NULL)
#define devm_of_platform_populate(d) 0
#define fwnode_iio_channel_get_by_name(n, m) ((struct iio_channel *)(n))
int iio_read_channel_raw(struct iio_channel *c, int *val);
int iio_read_channel_processed(struct iio_channel *c, int *val);
#define iio_channel_release(c) ((void)(c))
#endif
