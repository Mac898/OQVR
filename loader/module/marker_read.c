// SPDX-License-Identifier: GPL-2.0
/*
 * linux_log=1: reads Linux's own dump record and console zones (linux_log.h)
 * from Android's reserved ramoops RAM into /proc/oqvr_linux_log/{zones,dmesg,
 * console}, for the app's report after the warm return. Reads only, never
 * prints their text (Android's own console zone would keep it). Without
 * linux_log=1 it refuses to load and touches nothing.
 */
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/proc_fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include "linux_log.h"

static bool linux_log;
module_param(linux_log, bool, 0);

/* Each zone's ordered text, and the zones' summary. */
static struct {
	char *buf;
	size_t len;
} ll_text[LINUX_LOG_ZONES + 1];
static struct proc_dir_entry *ll_dir;

static ssize_t ll_read(struct file *f, char __user *ubuf, size_t n, loff_t *pos)
{
	unsigned long i = (unsigned long)PDE_DATA(file_inode(f));

	if (i > LINUX_LOG_ZONES)
		return -EINVAL;
	return simple_read_from_buffer(ubuf, n, pos, ll_text[i].buf, ll_text[i].len);
}

static const struct file_operations ll_fops = {
	.owner = THIS_MODULE,
	.read = ll_read,
	.llseek = default_llseek,
};

static void ll_free(void)
{
	unsigned int i;

	proc_remove(ll_dir);
	ll_dir = NULL;
	for (i = 0; i <= LINUX_LOG_ZONES; i++) {
		kvfree(ll_text[i].buf);
		ll_text[i].buf = NULL;
	}
}

/*
 * Map only when Android's own ramoops node (its pstore region, ordinary
 * non-secure RAM that Android maps and writes itself) holds the whole range,
 * and every page is RAM with a struct page.
 */
static void *ll_map(char *why, size_t whylen)
{
	struct page *pages[LINUX_LOG_SIZE / PAGE_SIZE];
	struct device_node *np;
	struct resource r;
	unsigned int i;
	int err;

	np = of_find_compatible_node(NULL, NULL, "ramoops");
	if (!np) {
		snprintf(why, whylen, "no ramoops node in Android's device tree");
		return NULL;
	}
	err = of_address_to_resource(np, 0, &r);
	of_node_put(np);
	if (err) {
		snprintf(why, whylen, "Android's ramoops node has no address (%d)", err);
		return NULL;
	}
	if (r.start > LINUX_LOG_PHYS ||
	    r.end < LINUX_LOG_PHYS + LINUX_LOG_SIZE - 1) {
		snprintf(why, whylen, "Android's ramoops region %pR does not hold %#llx+%#x",
			 &r, LINUX_LOG_PHYS, LINUX_LOG_SIZE);
		return NULL;
	}
	for (i = 0; i < ARRAY_SIZE(pages); i++) {
		unsigned long pfn = (LINUX_LOG_PHYS >> PAGE_SHIFT) + i;

		if (!pfn_valid(pfn)) {
			snprintf(why, whylen, "page %#lx is not RAM with a struct page", pfn);
			return NULL;
		}
		pages[i] = pfn_to_page(pfn);
	}
	return vmap(pages, ARRAY_SIZE(pages), VM_MAP | VM_IOREMAP,
		    pgprot_writecombine(PAGE_KERNEL));
}

static int ll_init(void)
{
	char why[160] = "";
	char *sum;
	size_t sl = 0;
	void *base;
	unsigned int i;
	int err = -ENOMEM;

	sum = kvzalloc(1024, GFP_KERNEL);
	if (!sum)
		return -ENOMEM;
	ll_text[LINUX_LOG_ZONES].buf = sum;
	base = ll_map(why, sizeof(why));
	if (!base) {
		sl += scnprintf(sum + sl, 1024 - sl, "unread %s\n", why[0] ? why : "vmap failed");
	} else {
		for (i = 0; i < LINUX_LOG_ZONES; i++) {
			const struct linux_log_zone *z = &linux_log_zones[i];
			unsigned int cap = z->size - LINUX_LOG_HDR, sig, start, used;
			long n;

			ll_text[i].buf = kvmalloc(cap, GFP_KERNEL);
			if (!ll_text[i].buf) {
				vunmap(base);
				goto fail;
			}
			n = linux_log_copy(base, z, (unsigned char *)ll_text[i].buf, cap,
					   &sig, &start, &used);
			if (n < 0) {
				ll_text[i].len = 0;
				sl += scnprintf(sum + sl, 1024 - sl,
						"%s invalid at %#llx: sig %08x start %u size %u capacity %u\n",
						z->name, LINUX_LOG_PHYS + z->off, sig, start, used, cap);
			} else {
				ll_text[i].len = n;
				sl += scnprintf(sum + sl, 1024 - sl,
						"%s valid at %#llx: start %u size %u capacity %u\n",
						z->name, LINUX_LOG_PHYS + z->off, start, used, cap);
			}
		}
		vunmap(base);
	}
	ll_text[LINUX_LOG_ZONES].len = sl;
	ll_dir = proc_mkdir("oqvr_linux_log", NULL);
	if (!ll_dir)
		goto fail;
	if (!proc_create_data("zones", 0400, ll_dir, &ll_fops, (void *)(unsigned long)LINUX_LOG_ZONES))
		goto fail;
	for (i = 0; i < LINUX_LOG_ZONES; i++)
		if (!proc_create_data(linux_log_zones[i].name, 0400, ll_dir, &ll_fops, (void *)(unsigned long)i))
			goto fail;
	/* Counts only: the zones' text never goes to this kernel's log. */
	pr_info("qkx_marker_read: linux_log: %s", sum);
	return 0;
fail:
	ll_free();
	return err;
}

static int __init qkx_marker_read_init(void)
{
	return linux_log ? ll_init() : -EINVAL;
}

static void __exit qkx_marker_read_exit(void)
{
	ll_free();
}

module_init(qkx_marker_read_init);
module_exit(qkx_marker_read_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Read Linux's retained log from Android's ramoops RAM");
