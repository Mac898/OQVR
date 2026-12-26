/* SPDX-License-Identifier: GPL-2.0-only */
/* Where this kernel placed its memory pools, for ion_secmap.c. */
#include <linux/of.h>
#include <linux/of_reserved_mem.h>

/*
 * The memory pools the device tree gives a size but no address (the remote
 * processors', Wi-Fi's, the secure display's and the trusted apps'): this kernel
 * chose their places at boot, and what uses them goes on across the jump. The
 * launch compares the places with what the next kernel leaves alone. The same
 * nodes count as in the kernel's own scan (drivers/of/fdt.c): available, a size,
 * no reg.
 */
static void dump_pools(void)
{
	struct device_node *parent = of_find_node_by_path("/reserved-memory");
	struct device_node *np;
	struct reserved_mem *pool;
	phys_addr_t end;
	int n = 0;

	if (!parent) {
		incomplete = "the device tree has no /reserved-memory";
		return;
	}
	for_each_child_of_node(parent, np) {
		if (of_find_property(np, "reg", NULL) || !of_find_property(np, "size", NULL) ||
		    !of_device_is_available(np))
			continue;
		pool = of_reserved_mem_lookup(np);
		if (!pool) {
			pr_info("ionsec: %s: the kernel has no record of this pool\n",
				kbasename(np->full_name));
			incomplete = "a memory pool's place is not known";
			continue;
		}
		/* the kernel found no room for it at boot: nothing can use it */
		if (!pool->size)
			continue;
		end = pool->base + pool->size;
		pr_info("ionsec: pool %s %pa-%pa\n", kbasename(np->full_name), &pool->base, &end);
		n++;
	}
	of_node_put(parent);
	pr_info("ionsec: pools %d\n", n);
}
