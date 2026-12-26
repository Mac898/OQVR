// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host test of the walks ion_secmap.ko makes its list from: the list is called
 * complete only if the GPU driver's secure memory adds up to its own count and
 * every memory pool's place is known.
 */
#include "shim.h"

static const char *incomplete;
static unsigned long total;
static int fails, checks;

static void emit(phys_addr_t start, size_t len)
{
	(void)start;
	total += len;
}

static unsigned long sg_total(struct sg_table *s, bool print)
{
	if (print)
		emit(s->pa, s->len);
	return s->len;
}

static void *lookup(const char *name);
#define qkx_lookup(n) lookup(n)
#include "kgsl_secmap.h"
#include "pool_secmap.h"

static void check(const char *what, bool ok)
{
	checks++;
	fails += !ok;
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

/* ---- the GPU driver ---- */
static struct kgsl_driver drv;
static struct kgsl_device gpu;
static struct page guard_page = { 0x81000000 }, *guard = &guard_page;
static struct kgsl_process_private proc;
static unsigned int slept;
static struct kgsl_mem_entry *late;	/* in the driver's list only after this many waits */
static unsigned int late_after;

static void *lookup(const char *name)
{
	return !strcmp(name, "kgsl_driver") ? (void *)&drv : &guard;
}

void msleep(unsigned int ms)
{
	(void)ms;
	if (++slept == late_after)
		proc.mem_idr.e[5] = late;
}

static void gpu_run(void)
{
	incomplete = NULL;
	total = slept = 0;
	dump_kgsl();
}

static void t_gpu(void)
{
	static struct sg_table a = { 0x82000000, 0x10000 }, b = { 0x83000000, 0x20000 },
			       c = { 0x84000000, 0x4000 }, g = { 0x85000000, 0x1000 },
			       plain = { 0x86000000, 0x8000 };
	static struct kgsl_mem_entry own = { { &a, 8 } }, ion = { { &b, 8 | 0x80 } },
				     open_ = { { &plain, 0 } }, third = { { &c, 8 } };
	static struct kgsl_global_memdesc glob = { .memdesc = { &g, 8 } };

	LIST_INIT(&gpu.globals);
	LIST_INIT(&drv.process_list);
	list_add_tail(&glob.node, &gpu.globals);
	list_add_tail(&proc.list, &drv.process_list);
	drv.devp[0] = &gpu;
	proc.mem_idr.e[1] = &own;
	proc.mem_idr.e[2] = &ion;
	proc.mem_idr.e[3] = &open_;

	/* guard page, global, own buffer */
	drv.stats.secure.v = 0x12000;
	gpu_run();
	check("gpu: found is what the driver counts: complete at the first look", !incomplete && !slept);
	check("gpu: an imported secure buffer is in the list, not in the comparison", total == 0x32000);

	drv.stats.secure.v = 0x16000;
	gpu_run();
	check("gpu: a buffer the driver counts and no list has: incomplete after a bounded wait",
	      incomplete && slept == KGSL_LOOKS - 1);

	drv.stats.secure.v = 0x32000;
	gpu_run();
	check("gpu: an imported buffer of the missing size does not hide the shortfall", incomplete);

	drv.stats.secure.v = 0x16000;
	late = &third;
	late_after = 3;
	gpu_run();
	check("gpu: a buffer listed a moment after it was counted: complete, listed once",
	      !incomplete && slept == 3 && total == 0x36000);
	proc.mem_idr.e[5] = NULL;
	late_after = 0;

	drv.stats.secure.v = 0x11000;
	gpu_run();
	check("gpu: more found than counted: incomplete", incomplete);
}

/* ---- the memory pools ---- */
static struct device_node nodes[] = {
	{ "adsp_region", false, true, false },
	{ "fixed_region@80000000", true, false, false },
	{ "off_region", false, true, true },
	{ "none_region", false, true, false },	/* no room at boot: size 0 */
	{ NULL }
};
static bool unknown;

struct device_node *of_find_node_by_path(const char *path)
{
	(void)path;
	return nodes;
}

struct device_node *next_node(struct device_node *prev)
{
	struct device_node *n = prev ? prev + 1 : nodes;

	return n->full_name ? n : NULL;
}

struct reserved_mem *of_reserved_mem_lookup(struct device_node *np)
{
	static struct reserved_mem adsp = { 0xfbc00000, 0xc00000 }, none;

	if (np == &nodes[3])
		return &none;
	return np == &nodes[0] && !unknown ? &adsp : NULL;
}

int main(void)
{
	t_gpu();
	incomplete = NULL;
	dump_pools();
	check("pools: only a node in use, with a size and no address, needs a place", !incomplete);
	unknown = true;
	dump_pools();
	check("pools: a pool the kernel has no record of: incomplete", incomplete);
	printf("%d/%d passed\n", checks - fails, checks);
	return fails != 0;
}
