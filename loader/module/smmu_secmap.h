/* SPDX-License-Identifier: GPL-2.0-only */
/* Read-only snapshot of the master-side secure SMMU page-table pages. The
 * struct layout follows the downstream kernel's drivers/iommu/arm-smmu.c; the
 * domain's VMID and TTBR attributes are checked against it before any walk. */
#include <linux/iommu.h>
#include <linux/io-pgtable.h>
#include <linux/platform_device.h>
#include "kgsl_iommu.h"
struct secmap_smmu_cfg {
 u8 cbndx, irptndx; u16 asid; u32 cbar, procid; int fmt;
 u16 min_asid, max_asid;
};
struct secmap_smmu_domain {
 void *smmu; struct device *dev; struct io_pgtable_ops *pgtbl_ops[2];
 const struct iommu_gather_ops *tlb_ops; struct secmap_smmu_cfg cfg;
 int stage; struct mutex init_mutex; spinlock_t cb_lock, sync_lock;
 struct io_pgtable_cfg pgtbl_cfg[2]; u32 attributes;
 bool slave_side_secure; u32 secure_vmid;
 struct list_head pte_info_list, unassign_list; struct mutex assign_lock;
 struct list_head secure_pool_list, nonsecure_pool; void *logger;
 struct iommu_domain domain;
};
struct secmap_pool_chunk { void *addr; size_t size; struct list_head list; };
static unsigned long smmu_tables;
static struct iommu_domain *seen_domains[256];
static unsigned int seen_count;

/* End of DRAM, resolved once at the start of the walk (see dump_smmu_tables).
 * high_memory is the top of the linear map, i.e. memblock_end_of_DRAM(); this
 * is 6 GiB on Quest 2 and 12 GiB on Quest Pro. pfn_valid() below rejects any
 * page above the real RAM top anyway, so the bound is only a coarse pre-filter. */
static phys_addr_t secmap_ram_top;
static void secmap_ram_resolve(void)
{
 secmap_ram_top = virt_to_phys(high_memory);
 pr_info("ionsec: ram top %pa\n", &secmap_ram_top);
}
static bool secmap_ram(phys_addr_t pa)
{
 return pa >= 0x80000000ULL && pa < secmap_ram_top && pfn_valid(PHYS_PFN(pa));
}
static void secmap_walk(phys_addr_t pa, unsigned int level, unsigned int entries)
{
 u64 *pte;
 unsigned int i;
 if (!secmap_ram(pa) || level > 3 || entries > 512) {
  pr_info("ionsec: smmu table %pa level %u entries %u, expected RAM below %pa, level 0-3, at most 512\n",
          &pa, level, entries, &secmap_ram_top);
  incomplete = "a secure SMMU page table is not where one can be";
  return;
 }
 emit(pa & PAGE_MASK, PAGE_SIZE);
 smmu_tables++;
 if (level == 3) return;
 pte = phys_to_virt(pa);
 for (i = 0; i < entries; i++) {
  u64 x = READ_ONCE(pte[i]);
  if ((x & 3) == 3)
   secmap_walk(x & GENMASK_ULL(47, 12), level + 1, 512);
 }
}
static void secmap_domain(struct iommu_domain *domain, const char *name)
{
 struct secmap_smmu_domain *d;
 struct secmap_pool_chunk *chunk;
 int vmid, ret;
 u64 ttbr;
 unsigned int i, levels, entries;
 unsigned long flags;
 if (!domain) return;
 for (i = 0; i < seen_count; i++) if (seen_domains[i] == domain) return;
 ret = iommu_domain_get_attr(domain, DOMAIN_ATTR_SECURE_VMID, &vmid);
 if (!ret && vmid == VMID_INVAL) return; /* not a secure domain */
 if (ret || vmid <= 0 || vmid >= 64) {
  pr_info("ionsec: smmu %s: secure vmid %d (error %d), expected 1-63 or %d\n",
          name, ret ? 0 : vmid, ret, VMID_INVAL);
  incomplete = "an SMMU domain's secure owner cannot be read";
  return;
 }
 ret = iommu_domain_get_attr(domain, DOMAIN_ATTR_TTBR0, &ttbr);
 if (ret == -ENODEV) return; /* never attached: it has no tables */
 if (ret) {
  pr_info("ionsec: smmu %s vmid=%d: table base not readable (error %d)\n", name, vmid, ret);
  incomplete = "a secure SMMU domain's table base cannot be read";
  return;
 }
 if (seen_count == ARRAY_SIZE(seen_domains)) {
  incomplete = "more secure SMMU domains than this module can hold";
  return;
 }
 d = container_of(domain, struct secmap_smmu_domain, domain);
 /* Tables the secure world made itself: not in this kernel's memory. */
 if (d->slave_side_secure) {
  pr_info("ionsec: smmu %s vmid=%d slave-side secure, not walked\n", name, vmid);
  return;
 }
 if (!d->pgtbl_ops[0] && !d->pgtbl_ops[1] && !(ttbr & GENMASK_ULL(47, 12)))
  return; /* a bypass domain: it has no tables */
 if (d->secure_vmid != vmid || d->stage != 0 ||
     (ttbr & GENMASK_ULL(47, 12)) !=
     (d->pgtbl_cfg[0].arm_lpae_s1_cfg.ttbr[0] & GENMASK_ULL(47, 12))) {
  pr_info("ionsec: smmu %s: vmid %u stage %d ttbr0 %#llx, expected vmid %d stage 0 ttbr0 %#llx\n",
          name, d->secure_vmid, d->stage, d->pgtbl_cfg[0].arm_lpae_s1_cfg.ttbr[0], vmid, ttbr);
  incomplete = "a secure SMMU domain is not laid out as expected";
  return;
 }
 seen_domains[seen_count++] = domain;
 pr_info("ionsec: smmu %s vmid=%d ias=%u oas=%u\n", name, vmid,
         d->pgtbl_cfg[0].ias, d->pgtbl_cfg[0].oas);
 mutex_lock(&d->assign_lock);
 spin_lock_irqsave(&d->cb_lock, flags);
 for (i = 0; i < 2; i++) {
  struct io_pgtable_cfg *c = &d->pgtbl_cfg[i];
  if (!d->pgtbl_ops[i]) continue;
  if (c->ias < 25 || c->ias > 48 || !(c->pgsize_bitmap & PAGE_SIZE) ||
      !(c->arm_lpae_s1_cfg.ttbr[0] & GENMASK_ULL(47, 12))) {
   pr_info("ionsec: smmu %s table %u: ias %u page sizes %#lx ttbr0 %#llx, expected ias 25-48, 4 KiB pages, a table\n",
           name, i, c->ias, c->pgsize_bitmap, c->arm_lpae_s1_cfg.ttbr[0]);
   incomplete = "a secure SMMU domain's tables are not laid out as expected";
   continue;
  }
  levels = DIV_ROUND_UP(c->ias - 12, 9);
  entries = 1U << (c->ias - 12 - 9 * (levels - 1));
  secmap_walk(c->arm_lpae_s1_cfg.ttbr[0] & GENMASK_ULL(47, 12), 4 - levels, entries);
  if (c->arm_lpae_s1_cfg.ttbr[1])
   secmap_walk(c->arm_lpae_s1_cfg.ttbr[1] & GENMASK_ULL(47, 12), 4 - levels, entries);
 }
 list_for_each_entry(chunk, &d->secure_pool_list, list)
  if (secmap_ram(virt_to_phys(chunk->addr))) emit(virt_to_phys(chunk->addr), chunk->size);
  else {
   pr_info("ionsec: smmu %s: a pool chunk of %zu bytes is not in RAM\n", name, chunk->size);
   incomplete = "a secure SMMU table pool chunk is not in RAM";
  }
 spin_unlock_irqrestore(&d->cb_lock, flags);
 mutex_unlock(&d->assign_lock);
}
static int secmap_device(struct device *dev, void *unused)
{
 secmap_domain(iommu_get_domain_for_dev(dev), dev_name(dev));
 return 0;
}
static void dump_smmu_tables(void)
{
 secmap_ram_resolve();
 if (kgsl_drv && kgsl_drv->devp[0]) {
  struct kgsl_pagetable *pt = kgsl_drv->devp[0]->mmu.securepagetable;
  if (pt && pt->priv) {
   struct kgsl_iommu_pt *ipt = pt->priv;
   secmap_domain(ipt->domain, "kgsl-secure");
  }
 }
 bus_for_each_dev(&platform_bus_type, NULL, NULL, secmap_device);
 pr_info("ionsec: smmu table pages=%lu domains=%u\n", smmu_tables, seen_count);
}
