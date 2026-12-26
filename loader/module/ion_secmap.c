// SPDX-License-Identifier: GPL-2.0
/*
 * Read-only list of the physical ranges stock ION has handed to secure VMs:
 * live buffers carrying ION_FLAG_SECURE or a CP flag, and the pages parked in
 * the system heap's secure pools. Those pages stay hyp-assigned across kexec,
 * and touching one from the next kernel hangs the CPU. It also says where this
 * kernel placed the device tree's memory pools that have no fixed address.
 *
 * Every structure read here is private to stock ION, kgsl or arm-smmu, so no
 * symbol CRC covers it: the loader's self-check (selfcheck.c, part of this
 * module too) compares the ones below with the running kernel first. A kernel
 * they do not fit gets no `ionsec: begin`; a list that turns out incomplete gets
 * `ionsec: refused` and no `ionsec: total`. The launch stops on either.
 */
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/rbtree.h>
#include <linux/scatterlist.h>
#include <linux/mm.h>
#include <linux/msm_ion.h>
#include "ion.h"			/* -I .../drivers/staging/android/ion (KSRC) */
#include "ion_system_heap.h"
#include <linux/kprobes.h>
#include <linux/delay.h>
#include "selfcheck.c"	/* one file per helper module */

/* selfcheck.c takes these two from the module it is part of. */
unsigned long (*qkx_lookup)(const char *);

int qkx_read(struct file *f, void *buf, size_t size, loff_t *pos)
{
	while (size) {
		ssize_t n = kernel_read(f, buf, size, pos);

		if (n <= 0)
			return n < 0 ? n : -EIO;
		buf += n;
		size -= n;
	}
	return 0;
}

static int resolve(void)
{
	struct kprobe kp = { .symbol_name = "kallsyms_lookup_name" };
	int ret = register_kprobe(&kp);

	if (ret)
		return ret;
	qkx_lookup = (void *)kp.addr;
	unregister_kprobe(&kp);
	return 0;
}

/* Why the list cannot be trusted; NULL while it can. */
static const char *incomplete;

#define SECURE_FLAGS	(ION_FLAG_SECURE | GENMASK(30, 17))

static phys_addr_t run_start, run_end;
static unsigned long total;

static void emit(phys_addr_t start, size_t len)
{
	total += len;
	if (run_end == start) {
		run_end += len;
		return;
	}
	if (run_end)
		pr_info("ionsec: %pa-%pa\n", &run_start, &run_end);
	run_start = start;
	run_end = start + len;
}

static void dump_pool(struct ion_page_pool *pool)
{
	struct page *page;

	mutex_lock(&pool->mutex);
	list_for_each_entry(page, &pool->high_items, lru)
		emit(page_to_phys(page), PAGE_SIZE << pool->order);
	list_for_each_entry(page, &pool->low_items, lru)
		emit(page_to_phys(page), PAGE_SIZE << pool->order);
	mutex_unlock(&pool->mutex);
}

static void dump_buffer(struct ion_buffer *buf, const char *what)
{
	struct scatterlist *sg;
	int i;

	if (!(buf->flags & SECURE_FLAGS) || !buf->sg_table)
		return;
	pr_info("ionsec: %s heap=%s flags=%#lx size=%zu\n", what,
		buf->heap->name, buf->flags, buf->size);
	for_each_sg(buf->sg_table->sgl, sg, buf->sg_table->nents, i)
		emit(sg_phys(sg), sg->length);
}

static unsigned long sg_total(struct sg_table *sgt, bool print)
{
	struct scatterlist *sg;
	unsigned long n = 0;
	int i;

	for_each_sg(sgt->sgl, sg, sgt->nents, i) {
		if (print)
			emit(sg_phys(sg), sg->length);
		n += sg->length;
	}
	return n;
}

#include "kgsl_secmap.h"
#include "smmu_secmap.h"
#include "pool_secmap.h"

static const struct qkx_layout secmap_layout[] = {
	QKX_FIELD(QKX_G_SECMAP, "ion_device", struct ion_device, dev),
	QKX_FIELD(QKX_G_SECMAP, "ion_device", struct ion_device, buffers),
	QKX_FIELD(QKX_G_SECMAP, "ion_device", struct ion_device, buffer_lock),
	QKX_FIELD(QKX_G_SECMAP, "ion_device", struct ion_device, lock),
	QKX_FIELD(QKX_G_SECMAP, "ion_device", struct ion_device, heaps),
	/* node and list are an unnamed union at the start: dev follows it */
	QKX_FIELD(QKX_G_SECMAP, "ion_buffer", struct ion_buffer, dev),
	QKX_FIELD(QKX_G_SECMAP, "ion_buffer", struct ion_buffer, heap),
	QKX_FIELD(QKX_G_SECMAP, "ion_buffer", struct ion_buffer, flags),
	QKX_FIELD(QKX_G_SECMAP, "ion_buffer", struct ion_buffer, size),
	QKX_FIELD(QKX_G_SECMAP, "ion_buffer", struct ion_buffer, sg_table),
	QKX_FIELD(QKX_G_SECMAP, "ion_heap", struct ion_heap, node),
	QKX_FIELD(QKX_G_SECMAP, "ion_heap", struct ion_heap, type),
	QKX_FIELD(QKX_G_SECMAP, "ion_heap", struct ion_heap, flags),
	QKX_FIELD(QKX_G_SECMAP, "ion_heap", struct ion_heap, name),
	QKX_FIELD(QKX_G_SECMAP, "ion_heap", struct ion_heap, free_list),
	QKX_FIELD(QKX_G_SECMAP, "ion_heap", struct ion_heap, free_lock),
	QKX_FIELD(QKX_G_SECMAP, "ion_system_heap", struct ion_system_heap, heap),
	QKX_FIELD(QKX_G_SECMAP, "ion_system_heap", struct ion_system_heap, secure_pools),
	QKX_FIELD(QKX_G_SECMAP, "ion_page_pool", struct ion_page_pool, high_items),
	QKX_FIELD(QKX_G_SECMAP, "ion_page_pool", struct ion_page_pool, low_items),
	QKX_FIELD(QKX_G_SECMAP, "ion_page_pool", struct ion_page_pool, mutex),
	QKX_FIELD(QKX_G_SECMAP, "ion_page_pool", struct ion_page_pool, order),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_driver", struct kgsl_driver, devp),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_driver", struct kgsl_driver, process_list),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_driver", struct kgsl_driver, proclist_lock),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_driver", struct kgsl_driver, stats),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_device", struct kgsl_device, globals),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_device", struct kgsl_device, mmu),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_mmu", struct kgsl_mmu, securepagetable),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_global_memdesc", struct kgsl_global_memdesc, memdesc),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_global_memdesc", struct kgsl_global_memdesc, node),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_memdesc", struct kgsl_memdesc, sgt),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_memdesc", struct kgsl_memdesc, flags),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_mem_entry", struct kgsl_mem_entry, memdesc),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_process_private", struct kgsl_process_private, list),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_process_private", struct kgsl_process_private, mem_lock),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_process_private", struct kgsl_process_private, mem_idr),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_pagetable", struct kgsl_pagetable, priv),
	QKX_FIELD(QKX_G_SECMAP, "kgsl_iommu_pt", struct kgsl_iommu_pt, domain),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_domain", struct secmap_smmu_domain, pgtbl_ops),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_domain", struct secmap_smmu_domain, stage),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_domain", struct secmap_smmu_domain, cb_lock),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_domain", struct secmap_smmu_domain, pgtbl_cfg),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_domain", struct secmap_smmu_domain, slave_side_secure),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_domain", struct secmap_smmu_domain, secure_vmid),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_domain", struct secmap_smmu_domain, assign_lock),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_domain", struct secmap_smmu_domain, secure_pool_list),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_domain", struct secmap_smmu_domain, domain),
	QKX_FIELD(QKX_G_SECMAP, "io_pgtable_cfg", struct io_pgtable_cfg, pgsize_bitmap),
	QKX_FIELD(QKX_G_SECMAP, "io_pgtable_cfg", struct io_pgtable_cfg, ias),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_secure_pool_chunk", struct secmap_pool_chunk, addr),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_secure_pool_chunk", struct secmap_pool_chunk, size),
	QKX_FIELD(QKX_G_SECMAP, "arm_smmu_secure_pool_chunk", struct secmap_pool_chunk, list),
	QKX_ENUM(QKX_G_SECMAP, DOMAIN_ATTR_TTBR0),
	QKX_ENUM(QKX_G_SECMAP, DOMAIN_ATTR_SECURE_VMID),
};

static int __init ion_secmap_init(void)
{
	struct ion_device *idev;
	struct ion_heap *heap;
	struct rb_node *n;
	const struct qkx_layout *const tables[] = { secmap_layout };
	const size_t counts[] = { ARRAY_SIZE(secmap_layout) };
	struct file *f;
	int vmid, i;

	i = resolve();
	if (!i)
		i = qkx_selfcheck(QKX_G_SECMAP, tables, counts, ARRAY_SIZE(tables));
	if (i) {
		pr_info("ionsec: the self-check refused this kernel (%d), nothing read\n", i);
		return i;
	}
	f = filp_open("/dev/ion", O_RDONLY, 0);
	if (IS_ERR(f))
		return PTR_ERR(f);
	idev = container_of((struct miscdevice *)f->private_data,
			    struct ion_device, dev);
	pr_info("ionsec: begin\n");
	dump_pools();

	mutex_lock(&idev->buffer_lock);
	for (n = rb_first(&idev->buffers); n; n = rb_next(n))
		dump_buffer(rb_entry(n, struct ion_buffer, node), "buffer");
	mutex_unlock(&idev->buffer_lock);

	down_read(&idev->lock);
	plist_for_each_entry(heap, &idev->heaps, node) {
		struct ion_system_heap *sys;
		struct ion_buffer *buf;

		/* Freed buffers wait here, still assigned, for the free thread. */
		if (heap->flags & ION_HEAP_FLAG_DEFER_FREE) {
			spin_lock(&heap->free_lock);
			list_for_each_entry(buf, &heap->free_list, list)
				dump_buffer(buf, "deferred");
			spin_unlock(&heap->free_lock);
		}
		if (heap->type != ION_HEAP_TYPE_SYSTEM)
			continue;
		sys = container_of(heap, struct ion_system_heap, heap);
		for (vmid = 0; vmid < VMID_LAST; vmid++)
			for (i = 0; i < MAX_ORDER; i++)
				if (sys->secure_pools[vmid][i])
					dump_pool(sys->secure_pools[vmid][i]);
	}
	up_read(&idev->lock);

	dump_kgsl();
	dump_smmu_tables();
	emit(0, 0);
	if (incomplete)
		pr_info("ionsec: refused: %s; the list above is not complete\n", incomplete);
	else
		pr_info("ionsec: total %lu KiB\n", total >> 10);
	filp_close(f, NULL);
	return -EAGAIN;
}
module_init(ion_secmap_init);
MODULE_LICENSE("GPL");
