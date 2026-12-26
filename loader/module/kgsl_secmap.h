/* SPDX-License-Identifier: GPL-2.0-only */
/* The GPU driver's secure buffers, for ion_secmap.c. */
#include "kgsl_device.h"

/* In the kernel; resolved at load time by name. */
static struct kgsl_driver *kgsl_drv;

/*
 * The GPU driver gives its secure buffers to a secure VM on its own. Returns
 * the bytes of those it allocated itself, which are the ones it counts in
 * stats.secure: an imported buffer (a user memory type in its flags) belongs to
 * its exporter and goes to *imported.
 */
static unsigned long kgsl_walk(bool print, unsigned long *imported)
{
	struct kgsl_device *device = kgsl_drv->devp[0];
	struct kgsl_process_private *private;
	struct kgsl_global_memdesc *md;
	struct kgsl_mem_entry *entry;
	struct page **guard;
	unsigned long own = 0, n;
	int id;

	*imported = 0;
	guard = (struct page **)qkx_lookup("kgsl_secure_guard_page");
	if (guard && *guard) {
		if (print)
			emit(page_to_phys(*guard), PAGE_SIZE);
		own += PAGE_SIZE;
	}
	if (device)
		list_for_each_entry(md, &device->globals, node)
			if ((md->memdesc.flags & KGSL_MEMFLAGS_SECURE) &&
			    md->memdesc.sgt)
				own += sg_total(md->memdesc.sgt, print);

	spin_lock(&kgsl_drv->proclist_lock);
	list_for_each_entry(private, &kgsl_drv->process_list, list) {
		spin_lock(&private->mem_lock);
		idr_for_each_entry(&private->mem_idr, entry, id) {
			if (!(entry->memdesc.flags & KGSL_MEMFLAGS_SECURE) ||
			    !entry->memdesc.sgt)
				continue;
			n = sg_total(entry->memdesc.sgt, print);
			if (entry->memdesc.flags & KGSL_MEMFLAGS_USERMEM_MASK)
				*imported += n;
			else
				own += n;
		}
		spin_unlock(&private->mem_lock);
	}
	spin_unlock(&kgsl_drv->proclist_lock);
	return own;
}

/*
 * A buffer is counted a moment before the driver lists it and until after it
 * has left the list, so a difference that goes away is normal: look again, for
 * half a second at most. One that stays is secure memory this list lacks: a
 * buffer whose unlock failed keeps its pages locked and counted, but is in no
 * list any more.
 */
#define KGSL_LOOKS	10
#define KGSL_WAIT_MS	50

static void dump_kgsl(void)
{
	unsigned long own, imported;
	long counted;
	int look;

	/* in the kernel: the self-check found it */
	kgsl_drv = (struct kgsl_driver *)qkx_lookup("kgsl_driver");
	if (!qkx_lookup("kgsl_secure_guard_page"))
		pr_info("ionsec: kgsl_secure_guard_page not found\n");
	for (look = 1; ; look++) {
		own = kgsl_walk(false, &imported);
		counted = atomic_long_read(&kgsl_drv->stats.secure);
		if (own == counted) {
			own = kgsl_walk(true, &imported);
			counted = atomic_long_read(&kgsl_drv->stats.secure);
		}
		if (own == counted || look == KGSL_LOOKS)
			break;
		msleep(KGSL_WAIT_MS);
	}
	pr_info("ionsec: kgsl secure found %lu KiB, driver counts %ld KiB (imported %lu KiB, look %d of %d)\n",
		own >> 10, counted >> 10, imported >> 10, look, KGSL_LOOKS);
	if (own != counted)
		incomplete = "the secure GPU memory found is not what the driver counts";
}
