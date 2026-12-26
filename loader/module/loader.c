// SPDX-License-Identifier: GPL-2.0
/* Experimental Meta Quest (Kona) ARM64 kexec module. Insertion stages by default.
 * All inputs are regular files directly under /data/local/tmp.
 * No partition/file writes and no sysfs command interface.
 */
#include <linux/cpu.h>
#include <linux/crc32.h>
#include <linux/device.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/ioport.h>
#include <linux/io.h>
#include <linux/iommu.h>
#include <linux/kprobes.h>
#include <linux/ktime.h>
#include <linux/kthread.h>
#include <linux/list.h>
#include <linux/mailbox_controller.h>
#include <linux/mailbox/qmp.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_runtime.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <asm/cacheflush.h>
#include <asm/memory.h>
#include <asm/pgtable.h>
#include <asm/sysreg.h>
#include <asm/unaligned.h>
#include <soc/qcom/scm.h>
#include "core.h" /* Matching kernel's drivers/usb/dwc3; no guessed offsets. */
#include "qkx_handoff.h"
#include "qkx_internal.h"
#include "unwind.h"

#define QKX_LO 0x90000000ULL
#define QKX_HI 0x93400000ULL
/* Entry = 2 MiB-aligned base (QKX_LO) + the Image's text_offset. Downstream
 * Oculus 4.19 Images use text_offset 0x80000 (the default, giving the historical
 * 0x90080000); a mainline arm64 Image declares text_offset 0 and is placed at
 * QKX_LO. Driven by the kernel_text_offset module param below. */
#define QKX_ENTRY (QKX_LO + kernel_text_offset)
#define QKX_INITRD 0x93000000ULL
#define QKX_DTB 0x93200000ULL
/* Includes held allocations that land inside the destination window. */
#define QKX_MAX_PAGES 32768
#define QKX_DESC_COUNT ((PAGE_SIZE - 16) / 16)

struct qkx_desc {
	u64 next;
	u64 count;
	struct { u64 source, destination; } entry[QKX_DESC_COUNT];
};

static char *image = "/data/local/tmp/qkx-Image";
static char *initrd = "/data/local/tmp/qkx-initramfs";
static char *dtb = "/data/local/tmp/qkx-boot.dtb";
static bool execute;
static bool preserve_watchdog;
static bool watchdog_recovery;
static bool watchdog_control;
static bool test_transition;
static bool test_full_copy;
static unsigned int test_cpus;
static unsigned int phase_delay_ms;
static bool post_shutdown_probe;
static unsigned int preflight_only;
static unsigned int core_hang_control;
static unsigned int secure_watchdog_control;
static bool warm_reset_test;
static bool flush_rpmh;
static bool suspend_syncboss;
static bool disconnect_qmp;
static char *syncboss_spi = "spi0.0";
static unsigned long kernel_text_offset = 0x80000;
static char *bypass_devices;
static bool bypass_resolve_only;
static bool selfcheck_only;
module_param(selfcheck_only, bool, 0);
MODULE_PARM_DESC(selfcheck_only, "Validate the other parameters and run the kernel compatibility self-check for the mode they select, with execute=1 also the jump's own read-only checks (devices, boot mode, SMMU streams, the handoff files, their policy and key), then return -ECANCELED (passed) or the refusal, with nothing staged or changed");
module_param(image, charp, 0);
module_param(initrd, charp, 0);
module_param(dtb, charp, 0);
module_param(execute, bool, 0);
module_param(preserve_watchdog, bool, 0);
module_param(watchdog_recovery, bool, 0);
module_param(watchdog_control, bool, 0);
module_param(test_transition, bool, 0);
module_param(test_full_copy, bool, 0);
module_param(test_cpus, uint, 0);
module_param(phase_delay_ms, uint, 0);
module_param(post_shutdown_probe, bool, 0);
MODULE_PARM_DESC(post_shutdown_probe, "Run scratch physical roundtrip after shutdown before real jump");
module_param(preflight_only, uint, 0);
module_param(core_hang_control, uint, 0);
module_param(secure_watchdog_control, uint, 0);
module_param(warm_reset_test, bool, 0);
MODULE_PARM_DESC(warm_reset_test, "Force the running Android kernel's Qualcomm warm-reboot path; no kexec staging");
module_param(flush_rpmh, bool, 0);
MODULE_PARM_DESC(flush_rpmh, "Call the exported rpmh_flush() on the apps RSC before the final jump, mirroring the cluster-idle-enter path so the RSC hardware isn't left with stale active-set state across kexec");
module_param(suspend_syncboss, bool, 0);
MODULE_PARM_DESC(suspend_syncboss, "Suspend the syncboss MCU (see syncboss_spi) through its PM callback before kexec, stopping active GPI DMA");
module_param(syncboss_spi, charp, 0);
MODULE_PARM_DESC(syncboss_spi, "SPI device name of the syncboss MCU (board-specific: spi0.0 on seacliff, spi1.0 on hollywood)");
module_param(kernel_text_offset, ulong, 0);
MODULE_PARM_DESC(kernel_text_offset, "ARM64 Image text_offset; entry = 0x90000000 + this. Default 0x80000 (downstream Oculus 4.19). Pass 0 for a mainline Image whose header text_offset is 0. Must equal the Image header's text_offset.");
module_param(bypass_devices, charp, 0);
MODULE_PARM_DESC(bypass_devices, "'/'-separated list of DT platform device names whose non-secure apps_smmu context bank is put into CB-level stage-1 bypass (clear SCTLR.M -> IOVA=PA) just before the jump, so a target kernel that leaves apps_smmu disabled can DMA with physical addresses. Separator is '/': it can't appear in a dev_name and is not shell-special, so the value needs no quoting through run.sh/adb/device-sh (a shell-special separator would be split by a shell layer and silently half-apply). Any char outside [alnum . , - _ @ : /] is rejected with -EINVAL. Each name is resolved to its SMMU master and flipped all-or-nothing under runtime guards (single stream, SMR mask==0, secure-SID denylist, CB-exclusivity, geometry, already-bypassed abort, readback+restore). The caller is responsible for the target being safe to bypass (quiesced) - the loader's guards are a backstop, not a vetting. For a QUP wrapper, every other serial engine linked to it by qcom,wrapper-core must reach runtime suspend within 1 s and is then held there until the jump (the syncboss SPI controller under suspend_syncboss=1 is quiesced by that suspend instead); otherwise the jump is refused before any CB is written. The named device is resolved by walking UP to its arm-smmu master, so name the fwspec-bearing node or a descendant of it. USB only: bypass_devices=a600000.dwc3 (its parent a600000.ssusb carries the stream; the gadget is suspended anyway). USB+syncboss: bypass_devices=a600000.dwc3/8c0000.qcom,qupv3_2_geni_se plus suspend_syncboss=1 (name the QUP WRAPPER, not the SE, which is a DT sibling; no quoting needed). Default empty.");
module_param(bypass_resolve_only, bool, 0);
MODULE_PARM_DESC(bypass_resolve_only, "Dry run: resolve every bypass_devices entry read-only through all guards and log each resolved CB/SID, then stop WITHOUT writing any CB and WITHOUT jumping. For a Phase-A pre-flight to confirm a multi-entry set resolves as expected before the real run. Requires bypass_devices and execute=0; pure register reads, no device risk.");
module_param(disconnect_qmp, bool, 0);
MODULE_PARM_DESC(disconnect_qmp, "Cleanly close Android AOP QMP channels and publish mcore LINK_DOWN before kexec");
MODULE_PARM_DESC(core_hang_control, "0: untouched; 1: report secure core-hang registers; 2: clear enable bit");
MODULE_PARM_DESC(secure_watchdog_control, "0: untouched; 1: report SCM availability; 2: try supported secure-watchdog disable signatures");
MODULE_PARM_DESC(phase_delay_ms, "Pause at pre-freeze checkpoints, maximum 5000 ms");
MODULE_PARM_DESC(preflight_only, "1: preflight; 2: GPU rehearsal; 3: combined CPU/physical rehearsal");
MODULE_PARM_DESC(preserve_watchdog, "Hand watchdog to target: bypass rejected secure disable");
MODULE_PARM_DESC(watchdog_recovery, "Keep apps WDT armed for an automatic diagnostic reset instead of quiescing it");
MODULE_PARM_DESC(watchdog_control, "After shutdown, latch a 10-second watchdog and spin for host timing calibration");
MODULE_PARM_DESC(execute, "Experimental irreversible jump after staging (default false)");

extern void qkx_enter(u64 pgd, u64 code, u64 descriptors, u64 entry, u64 fdt) __noreturn;
extern const char qkx_reloc_start[], qkx_reloc_end[];
extern const char qkx_probe_phys_start[], qkx_probe_phys_end[];
extern const char qkx_reloc_return_start[], qkx_reloc_return_end[];
extern unsigned long qkx_roundtrip(u64 pgd, u64 code, u64 descriptors,
				   u64 return_entry, u64 cookie);
static unsigned long (*lookup)(const char *);
unsigned long (*qkx_lookup)(const char *);
static struct page **owned;
static unsigned int nr_owned, nr_copies;

#define QKX_QMP_LINK_DOWN 0xFFFF0000
#define QKX_QMP_CH_DISCONNECTED 0xFFFF0000
#define QKX_QMP_LINK_CONNECTED 2

/* Private msm_qmp.c layouts from this exact Quest kernel build. They are used
 * only to enumerate the live driver's mailboxes; state transitions themselves
 * go through the driver's qmp_shutdown() and send_irq() implementations. */
struct qkx_qmp_mbox {
	struct list_head list;
	struct mbox_controller ctrl;
	int priority;
	u32 num_assigned;
	u32 num_shutdown;
	void __iomem *desc;
	bool rx_disabled;
	bool tx_sent;
	u32 idx_in_flight;
	u32 mcore_mbox_offset;
	u32 mcore_mbox_size;
	struct qmp_pkt rx_pkt;
	struct { u32 version, features; } version;
	int local_state;
	struct mutex state_lock;
	spinlock_t tx_lock;
	struct completion link_complete;
	struct completion ch_complete;
	struct delayed_work dwork;
	void *mdev;
};

struct qkx_qmp_device {
	struct device *dev;
	const char *name;
	struct list_head mboxes;
};

struct qkx_qmp_channel_desc {
	u32 link_state;
	u32 link_state_ack;
	u32 ch_state;
	u32 ch_state_ack;
	u32 mailbox_size;
	u32 mailbox_offset;
};

struct qkx_qmp_desc {
	u32 magic;
	u32 version;
	u32 features;
	struct qkx_qmp_channel_desc ucore;
	struct qkx_qmp_channel_desc mcore;
	u32 reserved;
};

/* Private fields this file reads, for selfcheck.c to compare with the running
 * kernel's BTF: struct dwc3 from the kernel's own core.h, the msm_qmp and
 * mirrors above (arm-smmu: qkx_smmu_layout below). */
const struct qkx_layout qkx_loader_layout[] = {
	QKX_FIELD(QKX_G_EXEC, "dwc3", struct dwc3, dev),
	QKX_FIELD(QKX_G_EXEC, "dwc3", struct dwc3, gadget_driver),
	QKX_FIELD(QKX_G_EXEC, "dwc3", struct dwc3, in_lpm),
	QKX_FIELD(QKX_G_QMP, "qmp_device", struct qkx_qmp_device, dev),
	QKX_FIELD(QKX_G_QMP, "qmp_device", struct qkx_qmp_device, name),
	QKX_FIELD(QKX_G_QMP, "qmp_device", struct qkx_qmp_device, mboxes),
	QKX_FIELD(QKX_G_QMP, "qmp_mbox", struct qkx_qmp_mbox, list),
	QKX_FIELD(QKX_G_QMP, "qmp_mbox", struct qkx_qmp_mbox, ctrl),
	QKX_FIELD(QKX_G_QMP, "qmp_mbox", struct qkx_qmp_mbox, num_assigned),
	QKX_FIELD(QKX_G_QMP, "qmp_mbox", struct qkx_qmp_mbox, desc),
	QKX_FIELD(QKX_G_QMP, "qmp_mbox", struct qkx_qmp_mbox, local_state),
	QKX_FIELD(QKX_G_QMP, "mbox_desc", struct qkx_qmp_desc, mcore),
	QKX_FIELD(QKX_G_QMP, "channel_desc", struct qkx_qmp_channel_desc, link_state),
	QKX_FIELD(QKX_G_QMP, "channel_desc", struct qkx_qmp_channel_desc, link_state_ack),
	QKX_FIELD(QKX_G_QMP, "channel_desc", struct qkx_qmp_channel_desc, ch_state),
	QKX_FIELD(QKX_G_QMP, "channel_desc", struct qkx_qmp_channel_desc, ch_state_ack),
};
const size_t qkx_loader_layout_n = ARRAY_SIZE(qkx_loader_layout);

static void qkx_copy_fromio32(void *dst, void __iomem *src, size_t len)
{
	u32 *d = dst;

	while (len >= sizeof(*d)) {
		*d++ = ioread32(src);
		src += sizeof(*d);
		len -= sizeof(*d);
	}
}

static void qkx_copy_toio32(void __iomem *dst, const void *src, size_t len)
{
	const u32 *s = src;

	while (len >= sizeof(*s)) {
		iowrite32(*s++, dst);
		dst += sizeof(*s);
		len -= sizeof(*s);
	}
}
static struct qkx_desc *first_desc, *last_desc;
static void *code_page, *pgd_page;
static bool ram_found;
static atomic_t *qkx_pm_abort_suspend;
static atomic_t qkx_suppress_wakeup_abort = ATOMIC_INIT(0);

static int qkx_wakeup_suppressor(void *unused)
{
	/* freeze_processes() clears pm_abort_suspend immediately before its
	 * loop. Keep it negative while that loop runs so USB/MCU wake IRQs cannot
	 * turn this irreversible reboot into a suspend-style -EBUSY abort.
	 */
	while (!kthread_should_stop() && atomic_read(&qkx_suppress_wakeup_abort)) {
		atomic_set(qkx_pm_abort_suspend, -1000000);
		cpu_relax();
	}
	return 0;
}

static int qkx_resolve(void)
{
	struct kprobe kp = { .symbol_name = "kallsyms_lookup_name" };
	int ret = register_kprobe(&kp);
	if (ret)
		return ret;
	lookup = (void *)kp.addr;
	qkx_lookup = lookup;
	unregister_kprobe(&kp);
	return 0;
}

/* Hold rejected pages until unload: do not allocate/free the same page forever. */
void *qkx_page(void)
{
	while (nr_owned < QKX_MAX_PAGES) {
		struct page *page = alloc_page(GFP_KERNEL | __GFP_ZERO | __GFP_RETRY_MAYFAIL);
		phys_addr_t pa;
		if (!page)
			return NULL;
		owned[nr_owned++] = page;
		pa = page_to_phys(page);
		if (pa < QKX_LO || pa >= QKX_HI)
			return page_address(page);
	}
	return NULL;
}

int qkx_add(void *source, u64 dest)
{
	unsigned int n;
	if (!last_desc || last_desc->count == QKX_DESC_COUNT) {
		struct qkx_desc *d = qkx_page();
		if (!d)
			return -ENOMEM;
		if (last_desc)
			last_desc->next = virt_to_phys(d);
		else
			first_desc = d;
		last_desc = d;
	}
	n = last_desc->count++;
	last_desc->entry[n].source = virt_to_phys(source);
	last_desc->entry[n].destination = dest;
	nr_copies++;
	return 0;
}

struct file *qkx_open(const char *path)
{
	struct file *f;
	const char *base;
	if (strncmp(path, "/data/local/tmp/", 16))
		return ERR_PTR(-EPERM);
	base = path + 16;
	if (!*base || strchr(base, '/') || !strcmp(base, ".") || !strcmp(base, ".."))
		return ERR_PTR(-EPERM);
	f = filp_open(path, O_RDONLY | O_NOFOLLOW, 0);
	if (!IS_ERR(f) && !S_ISREG(file_inode(f)->i_mode)) {
		filp_close(f, NULL);
		return ERR_PTR(-EINVAL);
	}
	return f;
}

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

static int qkx_stage(struct file *f, u64 dest, u64 file_size, u64 mem_size)
{
	loff_t pos = 0;
	u64 off;
	u32 crc = ~0U;
	for (off = 0; off < mem_size; off += PAGE_SIZE) {
		void *page = qkx_page();
		int ret;
		if (!page)
			return -ENOMEM;
		if (off < file_size) {
			ret = qkx_read(f, page, min_t(u64, PAGE_SIZE, file_size - off), &pos);
			if (ret)
				return ret;
			crc = crc32_le(crc, page, min_t(u64, PAGE_SIZE, file_size - off));
		}
		ret = qkx_add(page, dest + off);
		if (ret)
			return ret;
	}
	pr_info("quest_kexec: segment dest=%llx file=%llu memory=%llu crc32=%08x\n",
		dest, file_size, mem_size, crc ^ ~0U);
	return 0;
}

static int qkx_ram_cb(struct resource *res, void *arg)
{
	/* walk_system_ram_res uses inclusive ends. */
	if (res->start <= QKX_LO && res->end >= QKX_HI - 1)
		ram_found = true;
	return 0;
}

static int qkx_identity_map(void)
{
	u64 *pgd, *pud;
	phys_addr_t pa;
	size_t len = qkx_reloc_end - qkx_reloc_start;
	BUILD_BUG_ON(PAGE_SIZE != 4096);
	BUILD_BUG_ON(CONFIG_ARM64_VA_BITS != 39);
	if (len > PAGE_SIZE)
		return -E2BIG;
	code_page = qkx_page();
	pgd_page = qkx_page();
	pud = qkx_page();
	if (!code_page || !pgd_page || !pud)
		return -ENOMEM;
	pgd = pgd_page;
	pa = virt_to_phys(code_page);
	/* 39-bit/4K: L1 table points to L2 table, which maps one 2M block. */
	pgd[(pa >> 30) & 511] = virt_to_phys(pud) | PUD_TYPE_TABLE;
	pud[(pa >> 21) & 511] = (pa & PMD_MASK) | PMD_TYPE_SECT |
		PMD_SECT_AF | PMD_SECT_S | PMD_ATTRINDX(MT_NORMAL);
	memcpy(code_page, qkx_reloc_start, len);
	return 0;
}

static void qkx_release(void)
{
	/* Wipes the key page before it goes back to the allocator
	 * (__free_page does not zero) and thaws /data if still frozen. */
	qkx_handoff_release();
	while (nr_owned)
		__free_page(owned[--nr_owned]);
	vfree(owned);
	owned = NULL;
	first_desc = last_desc = NULL;
}

static int qkx_test_transition(void);

static int qkx_test_cpus(void)
{
	int (*freeze)(int) = (void *)lookup("freeze_secondary_cpus");
	void (*restore)(void) = (void *)lookup("enable_nonboot_cpus");
	int (*down)(unsigned int) = (void *)lookup("cpu_down");
	int (*up)(unsigned int) = (void *)lookup("cpu_up");
	int (*affinity)(struct task_struct *, const struct cpumask *) =
		(void *)lookup("set_cpus_allowed_ptr");
	cpumask_t saved, online, removed;
	int ret, affinity_ret, cpu;
	if (!freeze || !restore || !affinity || !down || !up)
		return -ENOENT;
	cpumask_copy(&saved, &current->cpus_allowed);
	cpumask_copy(&online, cpu_online_mask);
	cpumask_clear(&removed);
	if (!cpu_online(0))
		return -ENODEV;
	ret = affinity(current, cpumask_of(0));
	if (ret)
		return ret;
	pr_info("quest_kexec: reversible CPU offline test begins; online=%u\n",
		num_online_cpus());
	if (test_cpus == 1) {
		ret = freeze(0);
	} else {
		for_each_cpu(cpu, &online) {
			if (!cpu)
				continue;
			ret = down(cpu);
			pr_info("quest_kexec: cpu_down(%d)=%d\n", cpu, ret);
			if (ret)
				break;
			cpumask_set_cpu(cpu, &removed);
		}
	}
	pr_info("quest_kexec: CPU freeze returned %d; online=%u\n", ret,
		num_online_cpus());
	if (!ret && preflight_only == 3) {
		if (num_online_cpus() != 1)
			ret = -EBUSY;
		else
			ret = qkx_test_transition();
	}
	/* Required even if freeze partially fails: balances hotplug disable. */
	if (test_cpus == 1) {
		restore();
	} else {
		for_each_cpu(cpu, &removed) {
			int up_ret = up(cpu);
			pr_info("quest_kexec: cpu_up(%d)=%d\n", cpu, up_ret);
			if (up_ret)
				ret = up_ret;
		}
	}
	if (!cpumask_equal(&online, cpu_online_mask))
		ret = -EIO;
	affinity_ret = affinity(current, &saved);
	pr_info("quest_kexec: CPU restoration complete; online=%u affinity=%d result=%d\n",
		num_online_cpus(), affinity_ret, ret);
	return ret ? ret : affinity_ret;
}

static int qkx_test_full_copy(void)
{
	struct qkx_desc *src, *head = NULL, *prev = NULL, *d;
	unsigned int i, pages = 0, lists = 0;
	unsigned long flags, result;
	u64 start, elapsed;
	size_t len = qkx_reloc_end - qkx_reloc_start;
	size_t off = ALIGN(len, 16);
	size_t end_len = qkx_reloc_return_end - qkx_reloc_return_start;
	const unsigned long cookie = 0x514b5846554c4cUL;
	if (off + end_len > PAGE_SIZE || read_sysreg(CurrentEL) != 4)
		return -EINVAL;
	/* Clone the production descriptor chain but replace EVERY destination
	 * with a separately owned page. Original source/target descriptors stay
	 * untouched; the real boot destination is never accessed here.
	 */
	for (src = first_desc; src; src = src->next ? phys_to_virt(src->next) : NULL) {
		d = qkx_page();
		if (!d)
			return -ENOMEM;
		if (prev)
			prev->next = virt_to_phys(d);
		else
			head = d;
		prev = d;
		lists++;
		for (i = 0; i < src->count; i++) {
			void *dst = qkx_page();
			const u8 *s = phys_to_virt(src->entry[i].source);
			unsigned int j;
			if (!dst)
				return -ENOMEM;
			/* Every byte initially differs, including zero-filled tails. */
			for (j = 0; j < PAGE_SIZE; j++)
				((u8 *)dst)[j] = s[j] ^ 0xff;
			d->entry[i].source = src->entry[i].source;
			d->entry[i].destination = virt_to_phys(dst);
			d->count++;
			pages++;
		}
	}
	if (pages != nr_copies || !head)
		return -EINVAL;
	memset(code_page, 0, PAGE_SIZE);
	memcpy(code_page, qkx_reloc_start, len);
	memcpy(code_page + off, qkx_reloc_return_start, end_len);
	for (i = 0; i < nr_owned; i++)
		__flush_dcache_area(page_address(owned[i]), PAGE_SIZE);
	__flush_icache_range((unsigned long)code_page, (unsigned long)code_page + PAGE_SIZE);
	pr_emerg("quest_kexec: full scratch relocation starts: %u pages, %u descriptor pages\n",
		pages, lists);
	preempt_disable();
	local_irq_save(flags);
	start = ktime_get_ns();
	result = qkx_roundtrip(virt_to_phys(pgd_page), virt_to_phys(code_page),
		virt_to_phys(head), virt_to_phys(code_page) + off, cookie);
	elapsed = ktime_get_ns() - start;
	local_irq_restore(flags);
	preempt_enable();
	if (result != cookie)
		return -EIO;
	for (d = head; d; d = d->next ? phys_to_virt(d->next) : NULL)
		for (i = 0; i < d->count; i++)
			if (memcmp(phys_to_virt(d->entry[i].source),
				   phys_to_virt(d->entry[i].destination), PAGE_SIZE)) {
				pr_err("quest_kexec: full scratch copy mismatch\n");
				return -EIO;
			}
	pr_emerg("quest_kexec: full scratch relocation VERIFIED: %u pages, %u bytes, %llu us\n",
		pages, pages * (unsigned int)PAGE_SIZE, elapsed / 1000);
	return 0;
}

static int qkx_test_transition(void)
{
	unsigned long irq_flags, result;
	unsigned int i;
	size_t probe_len = qkx_probe_phys_end - qkx_probe_phys_start;
	size_t reloc_len = qkx_reloc_end - qkx_reloc_start;
	size_t return_len = qkx_reloc_return_end - qkx_reloc_return_start;
	size_t return_off = ALIGN(reloc_len, 16);
	struct qkx_desc *desc;
	void *source, *destination, *wsource, *wdestination;
	const unsigned long cookie = 0x514b5852454c4f43UL; /* QKXRELOC */
	if (probe_len > PAGE_SIZE || return_off + return_len > PAGE_SIZE ||
	    read_sysreg(CurrentEL) != 4)
		return -EINVAL;
	memset(code_page, 0, PAGE_SIZE);
	memcpy(code_page, qkx_probe_phys_start, probe_len);
	for (i = 0; i < nr_owned; i++)
		__flush_dcache_area(page_address(owned[i]), PAGE_SIZE);
	__flush_icache_range((unsigned long)code_page, (unsigned long)code_page + PAGE_SIZE);
	pr_info("quest_kexec: testing reversible MMU-off roundtrip\n");
	preempt_disable();
	local_irq_save(irq_flags);
	result = qkx_roundtrip(virt_to_phys(pgd_page), virt_to_phys(code_page), 0, 0, 0);
	local_irq_restore(irq_flags);
	preempt_enable();
	pr_info("quest_kexec: physical roundtrip returned; disabled SCTLR flags=%lx\n", result);
	if (result)
		return -EIO;

	source = qkx_page();
	destination = qkx_page();
	wsource = qkx_page();
	wdestination = qkx_page();
	desc = qkx_page();
	if (!source || !destination || !wsource || !wdestination || !desc)
		return -ENOMEM;
	for (i = 0; i < PAGE_SIZE; i++) {
		((u8 *)source)[i] = (u8)(i * 131 + 17);
		((u8 *)wsource)[i] = (u8)(i * 29 + 101) | 1;
	}
	memset(destination, 0xa5, PAGE_SIZE);
	memset(wdestination, 0xa5, PAGE_SIZE);
	desc->count = 2;
	desc->entry[0].source = virt_to_phys(source);
	desc->entry[0].destination = virt_to_phys(destination);
	/* Second entry exercises the QKX_WIPE flag (handoff key page). */
	desc->entry[1].source = virt_to_phys(wsource);
	desc->entry[1].destination = virt_to_phys(wdestination) | QKX_WIPE;

	memset(code_page, 0, PAGE_SIZE);
	memcpy(code_page, qkx_reloc_start, reloc_len);
	memcpy(code_page + return_off, qkx_reloc_return_start, return_len);
	for (i = 0; i < nr_owned; i++)
		__flush_dcache_area(page_address(owned[i]), PAGE_SIZE);
	__flush_icache_range((unsigned long)code_page, (unsigned long)code_page + PAGE_SIZE);
	pr_info("quest_kexec: testing physical relocation loop on one scratch page\n");
	preempt_disable();
	local_irq_save(irq_flags);
	result = qkx_roundtrip(virt_to_phys(pgd_page), virt_to_phys(code_page),
		virt_to_phys(desc), virt_to_phys(code_page) + return_off, cookie);
	local_irq_restore(irq_flags);
	preempt_enable();
	if (result != cookie) {
		pr_err("quest_kexec: relocation returned wrong cookie: %lx\n", result);
		return -EIO;
	}
	if (memcmp(source, destination, PAGE_SIZE)) {
		pr_err("quest_kexec: scratch relocation data mismatch\n");
		return -EIO;
	}
	/* The stub wrote with the MMU off and invalidated the wiped source.
	 * Nothing here wrote either page since the pre-entry flush, so any line
	 * refetched since is clean: clean+invalidate only drops it. */
	__flush_dcache_area(wsource, PAGE_SIZE);
	__flush_dcache_area(wdestination, PAGE_SIZE);
	for (i = 0; i < PAGE_SIZE; i++) {
		if (((u8 *)wsource)[i] || ((u8 *)wdestination)[i] != ((u8)(i * 29 + 101) | 1)) {
			pr_err("quest_kexec: WIPE relocation check failed at byte %u\n", i);
			return -EIO;
		}
	}
	pr_info("quest_kexec: WIPE entry copied and source zeroed correctly\n");
	pr_info("quest_kexec: physical relocation loop returned and copied scratch page correctly\n");
	return 0;
}

/* This path is deliberately separate from staging. It has not been validated
 * on Quest firmware. In particular Qualcomm DMA and watchdog shutdown need a
 * device-specific review before using execute=1 on hardware.
 */
static void qkx_phase(unsigned int phase, const char *message, bool may_pause)
{
	pr_emerg("quest_kexec: PHASE %02u: %s\n", phase, message);
	if (may_pause && phase_delay_ms)
		msleep(phase_delay_ms);
}

static int qkx_disconnect_aop_qmp(struct device *dev)
{
	struct qkx_qmp_device *mdev = dev_get_drvdata(dev);
	void (*shutdown)(struct mbox_chan *) = (void *)lookup("qmp_shutdown");
	void (*send_irq_fn)(void *) = (void *)lookup("send_irq");
	struct qkx_qmp_mbox *mbox;
	unsigned int i, wait;

	if (!mdev || !shutdown || !send_irq_fn || !mdev->name)
		return -ENOENT;
	if (list_empty(&mdev->mboxes))
		return -ENODEV;

	list_for_each_entry(mbox, &mdev->mboxes, list) {
		u32 assigned = READ_ONCE(mbox->num_assigned);
		struct qkx_qmp_desc desc;

		if (!mbox->desc || assigned > mbox->ctrl.num_chans)
			return -EINVAL;
		pr_emerg("quest_kexec: QMP %s closing %u assigned channels state=%d\n",
			 mdev->name, assigned, READ_ONCE(mbox->local_state));
		for (i = 0; i < assigned; i++)
			shutdown(&mbox->ctrl.chans[i]);

		/* qmp_shutdown() completes asynchronously in the driver's RX worker. */
		for (wait = 0; wait < 100; wait++) {
			if (READ_ONCE(mbox->local_state) == QKX_QMP_LINK_CONNECTED)
				break;
			msleep(10);
		}
		if (READ_ONCE(mbox->local_state) != QKX_QMP_LINK_CONNECTED)
			return -ETIMEDOUT;

		qkx_copy_fromio32(&desc, mbox->desc, sizeof(desc));
		desc.mcore.link_state = QKX_QMP_LINK_DOWN;
		desc.mcore.ch_state = QKX_QMP_CH_DISCONNECTED;
		desc.mcore.ch_state_ack = QKX_QMP_CH_DISCONNECTED;
		qkx_copy_toio32(mbox->desc + offsetof(struct qkx_qmp_desc, mcore),
				&desc.mcore, sizeof(desc.mcore));
		send_irq_fn(mdev);

		for (wait = 0; wait < 100; wait++) {
			if (ioread32(mbox->desc +
			    offsetof(struct qkx_qmp_desc, mcore.link_state_ack)) ==
			    QKX_QMP_LINK_DOWN)
				break;
			msleep(10);
		}
		qkx_copy_fromio32(&desc, mbox->desc, sizeof(desc));
		pr_emerg("quest_kexec: QMP %s down result mlink=%08x mack=%08x mch=%08x mcack=%08x\n",
			 mdev->name, desc.mcore.link_state,
			 desc.mcore.link_state_ack, desc.mcore.ch_state,
			 desc.mcore.ch_state_ack);
		if (desc.mcore.link_state_ack != QKX_QMP_LINK_DOWN)
			return -ETIMEDOUT;
	}
	return 0;
}

/* apps_smmu (apps-smmu@15000000) GR0 register offsets, from the stock
 * drivers/iommu/arm-smmu-regs.h. The USB controller is apps_smmu stream 0x0
 * (kona-usb.dtsi: ssusb@a600000 iommus = <&apps_smmu 0x0 0x0>). A target kernel
 * that leaves apps_smmu disabled DMAs with physical addresses, but the stream is
 * still attached to the stock kernel's translating context bank, so dwc3's
 * event-buffer/TRB DMA faults. Put just that one stream's S2CR into bypass so
 * physical DMA passes through 1:1. This touches only the non-secure USB stream:
 * no global SMMU reset, no secure context bank, no arm_smmu_enable_s1_translations. */
#define QKX_APPS_SMMU_PHYS		0x15000000ULL
#define QKX_APPS_SMMU_DEVNAME		"15000000.apps-smmu"
#define QKX_SMMU_GR0_ID0		0x20
#define QKX_SMMU_ID0_NUMSMRG		0xffu
#define QKX_SMMU_GR0_SMR(n)		(0x800 + ((n) << 2))
#define QKX_SMMU_SMR_VALID		(1u << 31)
#define QKX_SMMU_SMR_ID_SHIFT		0
#define QKX_SMMU_SMR_MASK_SHIFT		16
#define QKX_SMMU_SMR_FIELD		0x7fffu	/* arm-smmu-regs.h SMR id/mask fields */
#define QKX_SMMU_GR0_S2CR(n)		(0xc00 + ((n) << 2))
#define QKX_S2CR_TYPE_SHIFT		16
#define QKX_S2CR_TYPE_MASK		0x3u
#define QKX_S2CR_TYPE_TRANS		0u
#define QKX_S2CR_CBNDX_SHIFT		0
#define QKX_S2CR_CBNDX_MASK		0xffu

/* Context-bank geometry and register offsets, matching the stock arm-smmu.c /
 * arm-smmu-regs.h this build runs. The apps_smmu register window is 1 MB
 * (DT reg = <0x15000000 0x100000>); the context-bank space starts at window/2
 * (arm-smmu.c: smmu->cb_base = base + resource_size/2), and CB(n) sits at
 * cb_base + (n << pgshift) (ARM_SMMU_CB). pgshift and the implemented bank
 * count come from ID1 at runtime. For CB-level stage-1 bypass we clear only
 * SCTLR.M on the USB stream's own context bank: that is exactly how the driver
 * composes an S1_BYPASS domain (arm-smmu.c withholds SCTLR_M for
 * DOMAIN_ATTR_S1_BYPASS), and the display CB runs this way live, so it is a
 * proven on-device mode — unlike S2CR BYPASS, which QHEE rejects on this unit. */
#define QKX_APPS_SMMU_SIZE		0x100000UL
#define QKX_APPS_SMMU_CB_BASE_OFF	(QKX_APPS_SMMU_SIZE / 2)
#define QKX_SMMU_GR0_ID1		0x24
#define QKX_SMMU_ID1_PAGESIZE		(1u << 31)
#define QKX_SMMU_ID1_NUMCB_SHIFT	0
#define QKX_SMMU_ID1_NUMCB_MASK		0xffu
#define QKX_SMMU_CB_SCTLR		0x0
#define QKX_SMMU_CB_RESUME		0x8
#define QKX_SMMU_CB_FSR			0x58
#define QKX_SMMU_CB_S1_TLBIALL		0x618
#define QKX_SMMU_CB_TLBSYNC		0x7f0
#define QKX_SMMU_CB_TLBSTATUS		0x7f4
#define QKX_SMMU_SCTLR_M		(1u << 0)
#define QKX_SMMU_FSR_SS			(1u << 30)
#define QKX_SMMU_RESUME_TERMINATE	(1u << 0)
#define QKX_SMMU_TLBSTATUS_SACTIVE	(1u << 0)
#define QKX_SMMU_SYNC_VAL		0xffffffffu	/* QCOM_DUMMY_VAL (-1) */
#define QKX_SMMU_TLBSYNC_TIMEOUT_US	500000

/* Mirror of the stock arm-smmu.c private per-master cfg reached through the
 * public iommu_fwspec->iommu_priv:
 *   struct arm_smmu_master_cfg { struct arm_smmu_device *smmu; s16 smendx[]; };
 * smendx[i] is the S2CR/SMR index the driver assigned to fwspec->ids[i]. */
struct qkx_smmu_master_cfg { void *smmu; s16 smendx[]; };

static const struct qkx_layout qkx_smmu_layout[] = {
	QKX_FIELD(QKX_G_BYPASS, "arm_smmu_master_cfg", struct qkx_smmu_master_cfg, smmu),
	QKX_FIELD_NOSIZE(QKX_G_BYPASS, "arm_smmu_master_cfg", struct qkx_smmu_master_cfg, smendx),
};

/* Secure / firmware-owned apps_smmu SIDs that must NEVER be bypassed — a safety
 * backstop so a mistaken bypass_devices entry cannot flip a secure context bank
 * (an EL2/secure hazard). No qcom,secure-vmid exists in this DT, so this
 * denylist is the mechanism; it is NOT exhaustive and does NOT replace the
 * caller's per-target vetting. Each entry is an inclusive SID range (exact
 * SID = {s,s}); we only ever consider mask==0
 * streams (qkx_stream_resolve refuses a non-zero SMR mask), so a candidate
 * matches iff its SID falls in a range. */
struct qkx_sid_range { u16 lo, hi; };
static const struct qkx_sid_range qkx_sid_denylist[] = {
	/* Secure content / CP */
	{ 0x821, 0x821 },			/* display secure (SMR mask 0x400 also matches 0xc21, which is in the camera range below) */
	{ 0x2101, 0x2101 }, { 0x2103, 0x2104 },	/* Venus secure */
	{ 0x2123, 0x2124 },			/* CVP secure */
	{ 0x584, 0x59f },			/* QCEDEV crypto + adjacent fastrpc */
	/* Firmware-owned windows */
	{ 0x1000, 0x13ff },			/* NPU + CDSP cb1-8 (incl. 0x1009) */
	{ 0x1800, 0x1bff },			/* ADSP audio-ION / fastrpc / USB-audio (0x1801/0x1803-5/0x180f) */
	{ 0x800, 0xcff },			/* camera */
	{ 0x2000, 0x24ff },			/* camera CP / secure */
	{ 0xe0, 0xe0 }, { 0x4e0, 0x4e0 },	/* UFS */
	{ 0x541, 0x543 },			/* firmware-owned */
	/* NB: deliberately excludes USB SID 0x0 and the QUP2 SE-DMA SID 0x63
	 * (syncboss target) — both below the lowest range (0xe0). */
};

static bool qkx_sid_denied(u16 sid)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(qkx_sid_denylist); i++)
		if (sid >= qkx_sid_denylist[i].lo && sid <= qkx_sid_denylist[i].hi)
			return true;
	return false;
}

/* A bypass target named in bypass_devices. `lookup` points into the caller's
 * copy of the param string (alive for the whole operation). Resolve fills
 * sid/idx/cbndx/cb_phys; apply records orig_sctlr and sets applied so an
 * all-or-nothing undo can restore it exactly. There is no built-in allowlist:
 * any platform device name is accepted and the runtime guards (single stream,
 * SMR mask==0, secure-SID denylist, CB-exclusivity, geometry, already-bypassed
 * abort, readback+restore) are the backstop. The caller vets each target. */
#define QKX_BYPASS_MAX 8
struct qkx_bypass_stream {
	const char *lookup;
	u32 sid, cbndx;
	int idx;
	phys_addr_t cb_phys;
	u32 orig_sctlr;
	bool applied;
	/* The master's DT node (set by resolve): the node the serial engines
	 * sharing a QUP wrapper's stream point at. Pointer compare and phandle
	 * read only; the master stays bound while we run (userspace frozen). */
	const struct device_node *master_np;
};

/* find_dev signature (bus_find_device_by_name), passed down from qkx_execute. */
typedef struct device *(*qkx_find_dev_fn)(struct bus_type *, struct device *,
					  const char *);

/* Resolve one bypass target, read-only: find the named platform device, walk up
 * to its SMMU master, run every guard, and compute its CB register address.
 * Fills s->{sid,idx,cbndx,cb_phys}. The method keeps the S2CR TRANSLATE and (in
 * apply) clears only SCTLR.M on the CB — the driver's own S1_BYPASS mode, proven
 * live on the display CB and USB v4b. Only non-secure apps_smmu context banks are
 * ever touched. There is no expected-name/SID allowlist: whatever single stream
 * the named device resolves to is taken, and the guards are the backstop. */
static int qkx_stream_resolve(struct qkx_bypass_stream *s, void __iomem *gr0,
			      u32 numsmrg, const void *apps_smmu,
			      struct bus_type *platform_bus, qkx_find_dev_fn find_dev)
{
	const char *name = s->lookup;
	struct device *ldev, *dev;
	struct iommu_fwspec *fwspec = NULL;
	struct qkx_smmu_master_cfg *cfg;
	u32 sid, smr, smr_id, smr_mask, s2cr, type, id1, pgshift, numcb, cbndx;
	u32 n, cb_users;
	unsigned long cb_off;
	int idx, hops, ret = -EINVAL;

	ldev = find_dev(platform_bus, NULL, name);
	if (!ldev) {
		pr_emerg("quest_kexec: bypass: device %s not found; skipping\n", name);
		return -ENODEV;
	}
	/* The iommus binding is on the master (USB: the ssusb glue; a QUP SE: its
	 * wrapper), a parent of the looked-up device, so walk up a few levels. */
	for (dev = ldev, hops = 0; dev && hops < 4; dev = dev->parent, hops++) {
		if (dev->iommu_fwspec && dev->iommu_fwspec->num_ids >= 1 &&
		    dev->iommu_fwspec->iommu_priv) {
			fwspec = dev->iommu_fwspec;
			break;
		}
	}
	if (!fwspec) {
		pr_emerg("quest_kexec: bypass: no iommu_fwspec on %s or parents; skipping\n",
			 name);
		goto out;
	}
	/* Require exactly one stream so we flip one well-defined CB. Take whatever
	 * SID the device resolves to (no expected-name/SID allowlist); the guards
	 * below are the backstop and the caller vets the target. */
	if (fwspec->num_ids != 1) {
		pr_emerg("quest_kexec: bypass: %s master %s has num_ids=%u (want 1); refusing\n",
			 name, dev_name(dev), fwspec->num_ids);
		goto out;
	}
	sid = fwspec->ids[0];
	cfg = fwspec->iommu_priv;
	/* The CB writes are hard-wired to apps_smmu (0x15000000). Refuse
	 * unless this master is actually on apps_smmu — compare its arm_smmu_device
	 * (fwspec->iommu_priv->smmu) against apps_smmu's driver data. This
	 * structurally excludes the GPU SMMU and any other instance. */
	if (!apps_smmu || cfg->smmu != apps_smmu) {
		pr_emerg("quest_kexec: bypass: %s master %s is not on apps_smmu; refusing\n",
			 name, dev_name(dev));
		goto out;
	}
	idx = cfg->smendx[0];
	if (idx < 0 || (u32)idx >= numsmrg) {
		pr_emerg("quest_kexec: bypass: %s idx=%d out of range (numsmrg=%u); refusing\n",
			 name, idx, numsmrg);
		goto out;
	}
	/* SMR must be valid, exact-match (mask==0) and carry this SID. A non-zero
	 * mask could claim other SIDs' transactions (including a denylisted secure
	 * SID), so refuse it. */
	smr = readl_relaxed(gr0 + QKX_SMMU_GR0_SMR(idx));
	smr_id = (smr >> QKX_SMMU_SMR_ID_SHIFT) & QKX_SMMU_SMR_FIELD;
	smr_mask = (smr >> QKX_SMMU_SMR_MASK_SHIFT) & QKX_SMMU_SMR_FIELD;
	if (!(smr & QKX_SMMU_SMR_VALID) || smr_mask != 0 || smr_id != sid) {
		pr_emerg("quest_kexec: bypass: %s SMR[%d]=%#x (valid=%d id=%#x mask=%#x) not exact SID %#x; refusing\n",
			 name, idx, smr, !!(smr & QKX_SMMU_SMR_VALID),
			 smr_id, smr_mask, sid);
		goto out;
	}
	/* Secure / firmware-owned SID denylist backstop (mask==0, so an exact-SID
	 * test). This blocks a mistaken entry from flipping a secure CB. */
	if (qkx_sid_denied(sid)) {
		pr_emerg("quest_kexec: bypass: %s SID %#x is on the secure/off-limits denylist; refusing\n",
			 name, sid);
		goto out;
	}
	/* S2CR must translate; take its CB index. */
	s2cr = readl_relaxed(gr0 + QKX_SMMU_GR0_S2CR(idx));
	type = (s2cr >> QKX_S2CR_TYPE_SHIFT) & QKX_S2CR_TYPE_MASK;
	if (type != QKX_S2CR_TYPE_TRANS) {
		pr_emerg("quest_kexec: bypass: %s S2CR %#x TYPE=%u not TRANSLATE; refusing\n",
			 name, s2cr, type);
		goto out;
	}
	cbndx = (s2cr >> QKX_S2CR_CBNDX_SHIFT) & QKX_S2CR_CBNDX_MASK;
	/* CB-exclusivity: exactly one TRANSLATE S2CR may target this CB, else
	 * bypassing it would also bypass an unrelated stream. NOTE: this catches
	 * several SIDs sharing a CB; it does NOT catch one wrapper SID shared by
	 * several devices (a QUP wrapper's serial engines) — qkx_qup_check does. */
	cb_users = 0;
	for (n = 0; n < numsmrg; n++) {
		u32 r = readl_relaxed(gr0 + QKX_SMMU_GR0_S2CR(n));

		if (((r >> QKX_S2CR_TYPE_SHIFT) & QKX_S2CR_TYPE_MASK) ==
			QKX_S2CR_TYPE_TRANS &&
		    ((r >> QKX_S2CR_CBNDX_SHIFT) & QKX_S2CR_CBNDX_MASK) == cbndx)
			cb_users++;
	}
	if (cb_users != 1) {
		pr_emerg("quest_kexec: bypass: %s CB%u shared by %u TRANS streams (want 1); refusing\n",
			 name, cbndx, cb_users);
		goto out;
	}
	/* CB register geometry from ID1 (same as arm-smmu.c): require 4 KB pages so
	 * CB(cbndx) stays inside the mapped 1 MB window, cbndx within the implemented
	 * banks, and the whole CB register page inside the window. */
	id1 = readl_relaxed(gr0 + QKX_SMMU_GR0_ID1);
	pgshift = (id1 & QKX_SMMU_ID1_PAGESIZE) ? 16 : 12;
	numcb = (id1 >> QKX_SMMU_ID1_NUMCB_SHIFT) & QKX_SMMU_ID1_NUMCB_MASK;
	cb_off = QKX_APPS_SMMU_CB_BASE_OFF + ((unsigned long)cbndx << pgshift);
	if (pgshift != 12 || cbndx >= numcb || cb_off + SZ_4K > QKX_APPS_SMMU_SIZE) {
		pr_emerg("quest_kexec: bypass: %s cbndx=%u numcb=%u pgshift=%u off=%#lx geometry refuse\n",
			 name, cbndx, numcb, pgshift, cb_off);
		goto out;
	}
	s->sid = sid;
	s->idx = idx;
	s->cbndx = cbndx;
	s->cb_phys = QKX_APPS_SMMU_PHYS + cb_off;
	s->master_np = dev->of_node;
	pr_emerg("quest_kexec: bypass: resolved %s -> master %s sid=%#x idx=%d CB%u @%pa\n",
		 name, dev_name(dev), sid, idx, cbndx, &s->cb_phys);
	ret = 0;
out:
	put_device(ldev);
	return ret;
}

/* Apply one resolved stream: flip SCTLR.M to bypass and verify, recording the
 * original so a later all-or-nothing undo can restore it. */
static int qkx_stream_apply(struct qkx_bypass_stream *s)
{
	void __iomem *cb;
	u32 orig, want, back, fsr;
	int delay;

	cb = ioremap(s->cb_phys, SZ_4K);
	if (!cb)
		return -ENOMEM;
	/* A translating (atomic) domain has M=1 here; M=0 means a RAZ read
	 * (invisible/unpowered CB) or the wrong CB — abort rather than mistranslate. */
	orig = readl_relaxed(cb + QKX_SMMU_CB_SCTLR);
	if (!(orig & QKX_SMMU_SCTLR_M)) {
		pr_emerg("quest_kexec: bypass: %s CB%u SCTLR=%#x unexpected M=0 (RAZ or wrong CB); aborting\n",
			 s->lookup, s->cbndx, orig);
		iounmap(cb);
		return -EIO;
	}
	/* Terminate a stalled fault transaction (FSR.SS) and clear latched faults. */
	fsr = readl_relaxed(cb + QKX_SMMU_CB_FSR);
	if (fsr & QKX_SMMU_FSR_SS) {
		writel_relaxed(QKX_SMMU_RESUME_TERMINATE, cb + QKX_SMMU_CB_RESUME);
		mb();
	}
	if (fsr) {
		writel_relaxed(fsr, cb + QKX_SMMU_CB_FSR);
		mb();
		pr_emerg("quest_kexec: bypass: %s CB%u cleared FSR=%#x%s\n",
			 s->lookup, s->cbndx, fsr,
			 (fsr & QKX_SMMU_FSR_SS) ? " (SS: terminated)" : "");
	}
	/* Clear only SCTLR.M -> stage-1 bypass, preserving every other SCTLR bit. */
	want = orig & ~QKX_SMMU_SCTLR_M;
	writel_relaxed(want, cb + QKX_SMMU_CB_SCTLR);
	mb();
	/* CB-scoped stage-1 TLB invalidate + sync (never a global TLBI). */
	writel_relaxed(0, cb + QKX_SMMU_CB_S1_TLBIALL);
	mb();
	writel_relaxed(QKX_SMMU_SYNC_VAL, cb + QKX_SMMU_CB_TLBSYNC);
	for (delay = 0; delay < QKX_SMMU_TLBSYNC_TIMEOUT_US; delay++) {
		if (!(readl_relaxed(cb + QKX_SMMU_CB_TLBSTATUS) &
		      QKX_SMMU_TLBSTATUS_SACTIVE))
			break;
		udelay(1);
	}
	if (delay >= QKX_SMMU_TLBSYNC_TIMEOUT_US)
		pr_emerg("quest_kexec: bypass: %s CB%u TLBSYNC timeout after %dus (continuing)\n",
			 s->lookup, s->cbndx, delay);
	/* Readback-verify; on an unexpected trap restore the original and fail so the
	 * caller unwinds the whole set. */
	back = readl_relaxed(cb + QKX_SMMU_CB_SCTLR);
	if (back & QKX_SMMU_SCTLR_M) {
		writel_relaxed(orig, cb + QKX_SMMU_CB_SCTLR);
		mb();
		iounmap(cb);
		pr_emerg("quest_kexec: bypass: %s CB%u SCTLR readback %#x still M=1 (rejected?); restored %#x\n",
			 s->lookup, s->cbndx, back, orig);
		return -EIO;
	}
	s->orig_sctlr = orig;
	s->applied = true;
	iounmap(cb);
	pr_emerg("quest_kexec: bypass: %s CB%u SCTLR %#x -> %#x (stage-1 bypass, TLBSYNC %dus)\n",
		 s->lookup, s->cbndx, orig, back, delay);
	return 0;
}

/* Undo one applied stream (restore the recorded SCTLR), for an all-or-nothing
 * unwind when a later stream rejects. Returns 0 on verified restore, -errno if
 * the CB could not be put back: the caller must then treat the jump as
 * unsafe, because Android would be left with a bypassed CB. */
static int qkx_stream_undo(struct qkx_bypass_stream *s)
{
	void __iomem *cb;
	u32 back;

	if (!s->applied)
		return 0;
	cb = ioremap(s->cb_phys, SZ_4K);
	if (!cb) {
		pr_emerg("quest_kexec: bypass: %s CB%u undo ioremap FAILED; CB left bypassed (M=0)!\n",
			 s->lookup, s->cbndx);
		return -ENOMEM;
	}
	writel_relaxed(s->orig_sctlr, cb + QKX_SMMU_CB_SCTLR);
	mb();
	/* Read back and confirm the restore took (M set again). */
	back = readl_relaxed(cb + QKX_SMMU_CB_SCTLR);
	iounmap(cb);
	if (back != s->orig_sctlr) {
		pr_emerg("quest_kexec: bypass: %s CB%u undo readback %#x != %#x; CB may be left bypassed!\n",
			 s->lookup, s->cbndx, back, s->orig_sctlr);
		return -EIO;
	}
	s->applied = false;
	pr_emerg("quest_kexec: bypass: %s CB%u SCTLR restored to %#x (undo)\n",
		 s->lookup, s->cbndx, s->orig_sctlr);
	return 0;
}

/* Serial engines sharing a bypassed stream. A QUP wrapper's apps_smmu stream
 * carries the SE-DMA of every serial engine (SE) on that wrapper, and each SE's
 * DT node points at its wrapper with "qcom,wrapper-core" (read by the i2c,
 * HS-UART and SPI GENI drivers at probe). Clearing SCTLR.M on that context bank
 * makes any SE-DMA still running, or started before the jump, use its IOVA as
 * a physical address: stray writes into memory, or a secure-region access.
 *
 * The check decides from runtime PM and never reads SE registers. The GENI SE
 * drivers keep an SE runtime-active for the whole of a transfer: the i2c driver
 * takes a runtime reference before it programs SE-DMA and drops it only after
 * the transfer completed or was cancelled and its buffers were unmapped; the
 * HS-UART runtime suspend stops the RX sequencer (and with it RX DMA) first and
 * stays active if that fails. So a runtime-suspended SE has no DMA armed. The
 * SE registers that would show a transfer (SE_DMA_DEBUG_REG0, SE_DMA_TX/RX_LEN,
 * SE_GENI_STATUS) are not read: their clocks cannot be proven on here (a runtime
 * suspend that fails after turning the clocks off leaves the status active),
 * and a read of an unclocked SE can stall the bus.
 *
 * A suspended SE is then held there by disabling its runtime PM: any later
 * resume fails with -EACCES, and the i2c driver refuses a transfer outright
 * while its runtime PM is disabled. The HS-UART driver powers itself on by
 * hand when runtime PM is disabled, but only from tty open, close and ioctl
 * calls, which come from userspace (frozen). The hold lasts until the jump
 * and is re-checked on the last CPU just before it; every return to Android
 * re-enables runtime PM first.
 *
 * The SE whose client was quiesced by the loader itself (the syncboss SPI
 * controller under suspend_syncboss=1) is logged, not held: its client's
 * suspend is what quiesces it, as before.
 */
#define QKX_QUP_COMPAT "qcom,qupv3-geni-se"
#define QKX_QUP_LINK "qcom,wrapper-core"
/* Longer than the SE drivers' autosuspend delays (i2c 250 ms, HS-UART 150 ms,
 * SPI 250 ms), so an SE that finished its last transfer suspends in time. */
#define QKX_QUP_WAIT_MS 1000
#define QKX_QUP_POLL_MS 10

struct qkx_qup_sib {
	struct device *dev;
	bool exempt;	/* quiesced by its client's suspend: logged only */
	bool pinned;	/* runtime PM disabled by us while suspended */
};

static struct {
	int (*for_each_dev)(struct bus_type *, struct device *, void *,
			    int (*)(struct device *, void *));
	struct property *(*find_prop)(const struct device_node *, const char *, int *);
	int (*is_compat)(const struct device_node *, const char *);
	void (*rpm_disable)(struct device *, bool);
	void (*rpm_enable)(struct device *);
	int (*rpm_suspend)(struct device *, int);
	struct device *(*get_dev)(struct device *);
} qkx_qup;
static struct qkx_qup_sib *qkx_qup_sibs;
static unsigned int qkx_qup_n;

struct qkx_qup_scan {
	const struct device_node *wrapper;
	struct qkx_qup_sib *sibs;	/* NULL: count only */
	unsigned int n, max;
};

static int qkx_qup_scan_one(struct device *dev, void *data)
{
	struct qkx_qup_scan *sc = data;
	struct property *p;
	int len = 0;

	if (!dev->of_node)
		return 0;
	p = qkx_qup.find_prop(dev->of_node, QKX_QUP_LINK, &len);
	if (!p || !p->value || len != sizeof(__be32) ||
	    be32_to_cpup(p->value) != sc->wrapper->phandle)
		return 0;
	if (sc->sibs && sc->n < sc->max)
		sc->sibs[sc->n].dev = qkx_qup.get_dev(dev);
	sc->n++;
	return 0;
}

struct qkx_rpm_state {
	int status, usage, error;
	unsigned int depth;
	bool pending, bound;
};

/* Read without dev->power.lock. The decision rests only on runtime_status
 * read after __pm_runtime_disable() returned: with runtime PM disabled the PM
 * core changes no status by itself (rpm_suspend and rpm_resume both return
 * -EACCES), so that read is stable. The other fields are for the log. */
static void qkx_rpm_read(struct device *dev, struct qkx_rpm_state *st)
{
	st->status = READ_ONCE(dev->power.runtime_status);
	st->depth = dev->power.disable_depth;
	st->usage = atomic_read(&dev->power.usage_count);
	st->error = READ_ONCE(dev->power.runtime_error);
	st->pending = dev->power.request_pending;
	st->bound = READ_ONCE(dev->driver) != NULL;
}

static const char *qkx_rpm_name(int status)
{
	static const char *const names[] = {
		[RPM_ACTIVE] = "active", [RPM_RESUMING] = "resuming",
		[RPM_SUSPENDED] = "suspended", [RPM_SUSPENDING] = "suspending",
	};

	return status >= 0 && (unsigned int)status < ARRAY_SIZE(names) ? names[status] : "?";
}

/* Every SE's measured state, one line each, so a refusal carries its
 * evidence: status/d<disable_depth>/u<usage_count>/e<runtime_error>, plus
 * "pending" (a runtime PM request queued), "unbound" (no driver), "held"
 * (runtime PM disabled by us) or "client-quiesced" (logged only). */
static void qkx_qup_log(const char *what, unsigned int ms)
{
	unsigned int i;

	for (i = 0; i < qkx_qup_n; i++) {
		struct qkx_rpm_state st;

		qkx_rpm_read(qkx_qup_sibs[i].dev, &st);
		pr_emerg("quest_kexec: bypass: serial engine %s %s/d%u/u%d/e%d%s%s%s%s (%s, %u ms)\n",
			 dev_name(qkx_qup_sibs[i].dev), qkx_rpm_name(st.status),
			 st.depth, st.usage, st.error,
			 st.pending ? "/pending" : "",
			 st.bound ? "" : "/unbound",
			 qkx_qup_sibs[i].pinned ? "/held" : "",
			 qkx_qup_sibs[i].exempt ? "/client-quiesced" : "",
			 what, ms);
	}
}

/* Undo the hold on every SE and forget them. Idempotent; called on every
 * return to Android after a check. */
static void qkx_qup_release(void)
{
	unsigned int i;

	for (i = 0; i < qkx_qup_n; i++) {
		if (qkx_qup_sibs[i].pinned)
			qkx_qup.rpm_enable(qkx_qup_sibs[i].dev);
		put_device(qkx_qup_sibs[i].dev);
	}
	kfree(qkx_qup_sibs);
	qkx_qup_sibs = NULL;
	qkx_qup_n = 0;
}

/* Hold one SE runtime-suspended if it is. Returns true when held. */
static bool qkx_qup_hold(struct qkx_qup_sib *sib)
{
	struct qkx_rpm_state st;

	qkx_rpm_read(sib->dev, &st);
	if (st.status != RPM_SUSPENDED)
		return false;
	/* check_resume=true: a queued resume request is carried out first, so
	 * a pending transfer is not lost; the device then reads active below. */
	qkx_qup.rpm_disable(sib->dev, true);
	qkx_rpm_read(sib->dev, &st);
	if (st.status == RPM_SUSPENDED) {
		sib->pinned = true;
		return true;
	}
	/* It resumed under us: give it back, re-arm its autosuspend (a no-op
	 * while it is in use) and look again on the next poll. */
	qkx_qup.rpm_enable(sib->dev);
	qkx_qup.rpm_suspend(sib->dev, RPM_ASYNC | RPM_AUTO);
	return false;
}

/* For every resolved stream whose master is a QUP wrapper: find the SEs on it
 * and, unless dry, wait up to QKX_QUP_WAIT_MS for each (but the one quiesced by
 * its client) to be runtime-suspended and hold it there. Any SE still not
 * suspended at the deadline refuses the bypass (-EBUSY) with nothing held and
 * no CB written. A wrapper with no SE found refuses (-ENODEV): this kernel's
 * DT does not link SEs the way this check expects. dry: log only. */
static int qkx_qup_check(const struct qkx_bypass_stream *streams, int n,
			 struct bus_type *bus, struct device *quiesced, bool dry)
{
	struct qkx_qup_scan sc;
	ktime_t t0 = ktime_get();
	unsigned int total = 0, i, waited;
	int s;

	qkx_qup.for_each_dev = (void *)lookup("bus_for_each_dev");
	qkx_qup.find_prop = (void *)lookup("of_find_property");
	qkx_qup.is_compat = (void *)lookup("of_device_is_compatible");
	qkx_qup.rpm_disable = (void *)lookup("__pm_runtime_disable");
	qkx_qup.rpm_enable = (void *)lookup("pm_runtime_enable");
	qkx_qup.rpm_suspend = (void *)lookup("__pm_runtime_suspend");
	qkx_qup.get_dev = (void *)lookup("get_device");
	if (!qkx_qup.for_each_dev || !qkx_qup.find_prop || !qkx_qup.is_compat ||
	    !qkx_qup.rpm_disable || !qkx_qup.rpm_enable || !qkx_qup.rpm_suspend ||
	    !qkx_qup.get_dev) {
		pr_emerg("quest_kexec: bypass: serial-engine check symbols missing; refusing\n");
		return -ENOENT;
	}
	/* Count, then collect (nothing binds or unbinds while we are frozen; a
	 * different count on the second pass refuses). */
	for (s = 0; s < n; s++) {
		if (!streams[s].master_np)
			continue;
		sc = (struct qkx_qup_scan){ .wrapper = streams[s].master_np };
		if (streams[s].master_np->phandle)
			qkx_qup.for_each_dev(bus, NULL, &sc, qkx_qup_scan_one);
		if (!sc.n && qkx_qup.is_compat(streams[s].master_np, QKX_QUP_COMPAT)) {
			pr_emerg("quest_kexec: bypass: QUP wrapper %s has no serial engine linked by %s; unknown layout, refusing\n",
				 streams[s].lookup, QKX_QUP_LINK);
			return -ENODEV;
		}
		total += sc.n;
	}
	if (!total)
		return 0;
	qkx_qup_sibs = kcalloc(total, sizeof(*qkx_qup_sibs), GFP_KERNEL);
	if (!qkx_qup_sibs)
		return -ENOMEM;
	for (s = 0; s < n; s++) {
		if (!streams[s].master_np || !streams[s].master_np->phandle)
			continue;
		sc = (struct qkx_qup_scan){
			.wrapper = streams[s].master_np,
			.sibs = qkx_qup_sibs + qkx_qup_n, .max = total - qkx_qup_n,
		};
		qkx_qup.for_each_dev(bus, NULL, &sc, qkx_qup_scan_one);
		qkx_qup_n += min(sc.n, sc.max);
		if (sc.n > sc.max)
			break;
	}
	if (qkx_qup_n != total) {
		pr_emerg("quest_kexec: bypass: serial engines changed while counting (%u then %u); refusing\n",
			 total, qkx_qup_n);
		qkx_qup_release();
		return -EBUSY;
	}
	for (i = 0; i < qkx_qup_n; i++) {
		struct device *d = quiesced;
		int hops;

		for (hops = 0; d && hops < 8; d = d->parent, hops++)
			if (d == qkx_qup_sibs[i].dev)
				qkx_qup_sibs[i].exempt = true;
	}
	if (dry) {
		qkx_qup_log("found (dry run, nothing held)", 0);
		qkx_qup_release();
		return 0;
	}
	for (;;) {
		int busy = -1;

		for (i = 0; i < qkx_qup_n; i++)
			if (!qkx_qup_sibs[i].exempt && !qkx_qup_sibs[i].pinned &&
			    !qkx_qup_hold(&qkx_qup_sibs[i]) && busy < 0)
				busy = i;
		waited = (unsigned int)ktime_ms_delta(ktime_get(), t0);
		if (busy < 0) {
			qkx_qup_log("idle, held for the jump", waited);
			return 0;
		}
		if (waited >= QKX_QUP_WAIT_MS) {
			struct qkx_rpm_state st;

			qkx_qup_log("at the refusal", waited);
			qkx_rpm_read(qkx_qup_sibs[busy].dev, &st);
			pr_emerg("quest_kexec: bypass: serial engine %s still %s (usage %d) after %u ms of %u ms; refusing the bypass, no CB written\n",
				 dev_name(qkx_qup_sibs[busy].dev), qkx_rpm_name(st.status),
				 st.usage, waited, QKX_QUP_WAIT_MS);
			qkx_qup_release();
			return -EBUSY;
		}
		msleep(QKX_QUP_POLL_MS);
	}
}

/* On the last CPU, just before the jump: every held SE must still be held and
 * suspended. Past the point of no return there is no way back to Android, so
 * a broken hold resets the device (which re-initialises the SMMU) rather than
 * jumping with a possibly running transfer on a bypassed stream. */
static void qkx_qup_final(void)
{
	unsigned int i;

	if (!qkx_qup_n)
		return;
	for (i = 0; i < qkx_qup_n; i++) {
		struct qkx_rpm_state st;

		if (!qkx_qup_sibs[i].pinned)
			continue;
		qkx_rpm_read(qkx_qup_sibs[i].dev, &st);
		if (st.status != RPM_SUSPENDED || !st.depth) {
			qkx_qup_log("lost their hold before the jump", 0);
			panic("quest_kexec: serial engine %s left suspend before the jump",
			      dev_name(qkx_qup_sibs[i].dev));
		}
	}
	qkx_qup_log("still suspended at the jump", 0);
}

/* Resolve every configured stream read-only, then apply them all-or-nothing:
 * any resolve failure aborts before any write; any apply failure undoes the
 * streams already flipped. */
static int qkx_bypass_all(struct qkx_bypass_stream *streams, int n,
			  struct bus_type *platform_bus, qkx_find_dev_fn find_dev,
			  struct device *quiesced, bool dry)
{
	void __iomem *gr0;
	const void *apps_smmu;
	struct device *smmu_dev;
	u32 numsmrg;
	int i, j, ret;

	/* The apps_smmu arm_smmu_device, for the per-stream on-apps_smmu
	 * check. Pointer-compare only (never dereferenced), so dropping the device
	 * ref here is safe while the driver stays bound (it does, we are frozen). */
	smmu_dev = find_dev(platform_bus, NULL, QKX_APPS_SMMU_DEVNAME);
	apps_smmu = smmu_dev ? dev_get_drvdata(smmu_dev) : NULL;
	put_device(smmu_dev);
	if (!apps_smmu) {
		pr_emerg("quest_kexec: bypass: apps_smmu (%s) not found/bound; refusing all\n",
			 QKX_APPS_SMMU_DEVNAME);
		return -ENODEV;
	}
	gr0 = ioremap(QKX_APPS_SMMU_PHYS, SZ_4K);
	if (!gr0)
		return -ENOMEM;
	numsmrg = readl_relaxed(gr0 + QKX_SMMU_GR0_ID0) & QKX_SMMU_ID0_NUMSMRG;
	for (i = 0; i < n; i++) {
		ret = qkx_stream_resolve(&streams[i], gr0, numsmrg, apps_smmu,
					 platform_bus, find_dev);
		if (ret)
			goto out;
	}
	/* Two entries must not resolve to the same CB (the second apply would see
	 * M=0 and abort anyway, but reject up front). */
	for (i = 0; i < n; i++)
		for (j = i + 1; j < n; j++)
			if (streams[i].cbndx == streams[j].cbndx) {
				pr_emerg("quest_kexec: bypass: entries %d and %d share CB%u; refusing\n",
					 i, j, streams[i].cbndx);
				ret = -EINVAL;
				goto out;
			}
	/* Before any CB write: the other serial engines on a QUP wrapper's
	 * stream must be idle and held so for the jump (dry: listed only). */
	ret = qkx_qup_check(streams, n, platform_bus, quiesced, dry);
	if (ret)
		goto out;
	if (dry) {
		/* bypass_resolve_only: every stream resolved read-only and passed all
		 * guards; stop before any CB write so a Phase-A pre-flight can confirm
		 * the resolution from the log. */
		pr_emerg("quest_kexec: bypass: DRY RUN — %d stream(s) resolved, no CB written, no jump\n",
			 n);
		ret = 0;
		goto out;
	}
	for (i = 0; i < n; i++) {
		ret = qkx_stream_apply(&streams[i]);
		if (ret) {
			int undo_fail = 0;

			while (--i >= 0)
				if (qkx_stream_undo(&streams[i]))
					undo_fail = 1;
			/* Fail-closed: a clean undo restores every flipped CB, so
			 * we can safely abort the jump and return to Android. But if an undo
			 * could NOT put a CB back, Android would resume with a non-secure CB
			 * stuck in IOVA=PA bypass — its own DMA through it would corrupt RAM.
			 * Do not return to Android in that state: panic so the reset re-inits
			 * the SMMU via PBL and clears the stuck bypass. (Only reachable with
			 * >1 entry; a single-entry run self-restores in qkx_stream_apply.) */
			if (undo_fail) {
				iounmap(gr0);
				panic("quest_kexec: bypass undo left a CB bypassed; resetting to restore SMMU state");
			}
			goto out;
		}
	}
	ret = 0;
out:
	if (ret)
		qkx_qup_release();
	iounmap(gr0);
	return ret;
}

/* Parse the bypass_devices list in `buf` (modified in place; each stream's lookup
 * points into it, so buf must outlive the streams) into the streams array.
 * De-dups. Returns the count or -errno. No hardware access, so also usable at
 * init to validate the param.
 *
 * Separator is '/'. It can never appear in a device's dev_name and is not special
 * to any shell, so the value needs no quoting anywhere (run.sh passes it unquoted
 * through `adb shell` to the device shell; a shell-special separator like ';' or
 * whitespace would be split by that shell and SILENTLY half-apply the bypass — the
 * v3 stale-translation hazard with no loader error). As defense in depth we first
 * reject any character outside the safe device-name+'/' set (covers ';', spaces,
 * and every shell metacharacter), so a mis-quoted value fails loudly, not silently. */
static int qkx_parse_bypass(char *buf, struct qkx_bypass_stream *streams, int max)
{
	char *tok, *p = buf;
	int n = 0, i;

	for (i = 0; buf[i]; i++) {
		char c = buf[i];

		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
		      (c >= 'A' && c <= 'Z') || c == '/' || c == '.' ||
		      c == ',' || c == '-' || c == '_' || c == '@' || c == ':')) {
			pr_emerg("quest_kexec: bypass: bypass_devices has illegal char %#04x (separator is '/', no quoting/whitespace/';'); refusing\n",
				 (unsigned char)c);
			return -EINVAL;
		}
	}
	while ((tok = strsep(&p, "/")) != NULL) {
		tok = strim(tok);
		if (!*tok)
			continue;
		for (i = 0; i < n; i++)
			if (!strcmp(streams[i].lookup, tok))
				break;
		if (i < n)
			continue;		/* de-dup */
		if (n >= max)
			return -E2BIG;
		memset(&streams[n], 0, sizeof(streams[n]));
		streams[n].lookup = tok;
		n++;
	}
	return n;
}

static bool qkx_bypass_configured(void)
{
	return bypass_devices && *bypass_devices;
}

/* Top-level entry. From qkx_execute (dry=false, after the masters are quiesced)
 * it resolves + flips; from qkx_init with bypass_resolve_only (dry=true) it
 * resolves + logs only. Owns the copy of bypass_devices the lookups point into. */
static int qkx_run_bypass(struct bus_type *platform_bus, qkx_find_dev_fn find_dev,
			  struct device *quiesced, bool dry)
{
	struct qkx_bypass_stream streams[QKX_BYPASS_MAX];
	char *copy;
	int n, ret;

	if (!qkx_bypass_configured())
		return 0;
	copy = kstrdup(bypass_devices, GFP_KERNEL);
	if (!copy)
		return -ENOMEM;
	/* streams[].lookup point into `copy`, so it must outlive qkx_bypass_all. */
	n = qkx_parse_bypass(copy, streams, QKX_BYPASS_MAX);
	if (n < 0) {
		kfree(copy);
		return n;		/* malformed / too many */
	}
	if (n == 0) {
		/* A non-empty bypass_devices (e.g. ",") that yields no entries
		 * is a configuration error — refuse rather than silently jump with no
		 * bypass applied. */
		pr_emerg("quest_kexec: bypass: bypass_devices='%s' parsed to 0 entries; refusing\n",
			 bypass_devices);
		kfree(copy);
		return -EINVAL;
	}
	ret = qkx_bypass_all(streams, n, platform_bus, find_dev, quiesced, dry);
	kfree(copy);
	return ret;
}

/* The window the payload is copied to must be System RAM as a whole. */
static int qkx_check_window(void)
{
	int (*walk_ram)(u64, u64, void *, int (*)(struct resource *, void *)) =
		(void *)lookup("walk_system_ram_res");
	int ret;

	if (!walk_ram)
		return -ENOENT;
	ram_found = false;
	ret = walk_ram(QKX_LO, QKX_HI - 1, NULL, qkx_ram_cb);
	if (ret || !ram_found) {
		qkx_refuse("%#llx-%#llx is not one range of System RAM (walk returned %d)",
			   QKX_LO, QKX_HI - 1, ret);
		return -ERANGE;
	}
	return 0;
}

/* What qkx_execute() needs from this kernel and this board, checked before
 * anything is staged or changed, so that a kernel it does not fit is refused
 * with Android untouched instead of after the freeze. Reads only: kernel
 * memory, and the apps_smmu's stream registers (the bypass_resolve_only path).
 * qkx_execute() checks the same again when it takes its own references. */
static int qkx_preflight(void)
{
	const u32 *mode = (void *)lookup("__boot_cpu_mode");
	bool (*stuck)(void) = (void *)lookup("cpus_are_stuck_in_kernel");
	struct bus_type *platform_bus = (void *)lookup("platform_bus_type");
	qkx_find_dev_fn find_dev = (void *)lookup("bus_find_device_by_name");
	struct bus_type *spi_bus = suspend_syncboss ? (void *)lookup("spi_bus_type") : NULL;
	enum { GPU, WDT, USB, QMP, MCU };
	const struct {
		const char *name;
		struct bus_type *bus;
		bool wanted;
	} need[] = {
		[GPU] = { "3d00000.qcom,kgsl-3d0", platform_bus, true },
		[WDT] = { "17c10000.qcom,wdt", platform_bus, true },
		[USB] = { "a600000.dwc3", platform_bus, true },
		[QMP] = { "c300000.qcom,qmp-aop", platform_bus, disconnect_qmp },
		[MCU] = { syncboss_spi, spi_bus, suspend_syncboss },
	};
	struct device *dev, *quiesced = NULL;
	unsigned int i;
	int ret;

	if (!mode || !stuck || !platform_bus || !find_dev || (suspend_syncboss && !spi_bus))
		return -ENOENT;
	ret = qkx_check_window();
	if (ret)
		return ret;
	if (read_sysreg(CurrentEL) != 4 || mode[0] != 0xe11 || mode[1] != 0xe11) {
		qkx_refuse("CurrentEL %#llx, boot modes %#x and %#x; expected 0x4, 0xe11 and 0xe11 (EL1)",
			   (u64)read_sysreg(CurrentEL), mode[0], mode[1]);
		return -EOPNOTSUPP;
	}
	if (stuck()) {
		qkx_refuse("a CPU is stuck in the kernel, expected none");
		return -EBUSY;
	}
	for (i = 0; i < ARRAY_SIZE(need); i++) {
		const void *priv, *back;

		if (!need[i].wanted)
			continue;
		dev = find_dev(need[i].bus, NULL, need[i].name);
		priv = dev ? dev_get_drvdata(dev) : NULL;
		/* a preserved watchdog is only its registers: no driver call */
		if (i == WDT && dev && preserve_watchdog) {
			put_device(dev);
			continue;
		}
		if (!dev || !dev->driver || !priv) {
			qkx_refuse("device %s: %s, expected a device with a bound driver",
				   need[i].name, !dev ? "not found" :
				   !dev->driver ? "no driver bound" : "no driver data");
			put_device(dev);
			return -ENODEV;
		}
		/* struct dwc3 and the qmp_device mirror point back at their device */
		back = i == USB ? ((const struct dwc3 *)priv)->dev :
			i == QMP ? ((const struct qkx_qmp_device *)priv)->dev : dev;
		if (back != dev) {
			qkx_refuse("device %s: its driver data does not point back at it",
				   need[i].name);
			put_device(dev);
			return -EPROTO;
		}
		if (i == MCU) {
			if (!dev->driver->pm || !dev->driver->pm->suspend ||
			    !dev->driver->pm->resume) {
				qkx_refuse("device %s: driver %s has no suspend and resume, expected both",
					   need[i].name, dev->driver->name);
				put_device(dev);
				return -ENODEV;
			}
			quiesced = dev;		/* kept for the list below */
			continue;
		}
		put_device(dev);
	}
	ret = qkx_run_bypass(platform_bus, find_dev, quiesced, true);
	put_device(quiesced);
	if (ret)
		qkx_refuse("bypass_devices=%s does not resolve here (%d; the bypass lines above say why)",
			   bypass_devices, ret);
	return ret;
}

/* The glue's own state (dwc3-msm): controller clocks off. */
static bool qkx_usb_clocks_off(void *dwc)
{
	return atomic_read(&((struct dwc3 *)dwc)->in_lpm);
}

static int __maybe_unused qkx_execute(void)
{
	void (*prepare)(char *) = (void *)lookup("kernel_restart_prepare");
	void (*migrate)(void) = (void *)lookup("migrate_to_reboot_cpu");
	void (*hotplug_enable)(void) = (void *)lookup("cpu_hotplug_enable");
	void (*shutdown_cpus)(void) = (void *)lookup("machine_shutdown");
	bool *kexec_progress = (void *)lookup("kexec_in_progress");
	bool (*stuck)(void) = (void *)lookup("cpus_are_stuck_in_kernel");
	const u32 *mode = (void *)lookup("__boot_cpu_mode");
	int (*freeze_users)(void) = (void *)lookup("freeze_processes");
	void (*thaw_users)(void) = (void *)lookup("thaw_processes");
	void (*sleep_lock)(void) = (void *)lookup("lock_system_sleep");
	void (*sleep_unlock)(void) = (void *)lookup("unlock_system_sleep");
	bool *events_check_enabled = (void *)lookup("events_check_enabled");
	int (*gpu_suspend)(struct device *) = (void *)lookup("adreno_pm_suspend");
	int (*gpu_resume)(struct device *) = (void *)lookup("adreno_pm_resume");
	ssize_t (*watchdog_disable)(struct device *, struct device_attribute *,
		const char *, size_t) = (void *)lookup("wdog_disable_set");
	struct bus_type *platform_bus = (void *)lookup("platform_bus_type");
	struct bus_type *spi_bus = (void *)lookup("spi_bus_type");
	struct device *(*find_dev)(struct bus_type *, struct device *, const char *) =
		(void *)lookup("bus_find_device_by_name");
	int (*suspend_dwc3_gadget)(void *) =
		(void *)lookup("dwc3_gadget_suspend");
	int (*resume_dwc3_gadget)(void *) =
		(void *)lookup("dwc3_gadget_resume");
	int (*rpmh_flush_fn)(const struct device *) =
		(void *)lookup("rpmh_flush");
	/* Optional diagnostic: if the CPU freeze ever aborts (a wake IRQ beating
	 * the negative pm_abort_suspend margin seeded before machine_shutdown),
	 * name the source before panicking. Use pm_get_active_wakeup_sources(),
	 * which fills a buffer via scnprintf, rather than
	 * pm_print_active_wakeup_sources(), which emits through pr_debug and is
	 * silent on a production build. NULL-guarded at the call site,
	 * so a missing symbol can never affect staging or the normal jump path. */
	void (*get_wakeup_sources)(char *, size_t) =
		(void *)lookup("pm_get_active_wakeup_sources");
	struct device *gpu, *watchdog, *usb_core = NULL, *rpmh_dev = NULL;
	struct device *syncboss = NULL, *qmp_dev = NULL;
	struct task_struct *wakeup_suppressor = NULL;
	struct qkx_undo undo = { };	/* what to start again if we stop */
	void __iomem *wdt_regs = NULL;
	bool sleep_locked = false;
	bool froze = false;
	bool events_check_was = false;
	bool events_check_cleared = false;
	unsigned int i;
	int ret;
	qkx_phase(1, "symbol lookups returned", true);
	if (!prepare || !migrate || !hotplug_enable || !shutdown_cpus ||
	    !stuck || !mode)
		return -ENOENT;
	pr_emerg("quest_kexec: native shutdown symbols ready; kexec_in_progress=%s\n",
		 kexec_progress ? "available" : "compiled out");
	qkx_pm_abort_suspend = (void *)lookup("pm_abort_suspend");
	if (!freeze_users || !thaw_users || !sleep_lock || !sleep_unlock ||
	    !events_check_enabled || !qkx_pm_abort_suspend || !gpu_suspend || !gpu_resume ||
	    !watchdog_disable || !platform_bus || !find_dev ||
	    !suspend_dwc3_gadget || !resume_dwc3_gadget ||
	    (suspend_syncboss && !spi_bus))
		return -ENOENT;
	/* No EL2 recovery/HVC assumptions: this implementation supports EL1 boot. */
	if (read_sysreg(CurrentEL) != 4 || mode[0] != 0xe11 || mode[1] != 0xe11)
		return -EOPNOTSUPP;
	if (stuck())
		return -EBUSY;
	qkx_phase(2, "EL1 and CPU checks passed; looking up GPU", true);
	gpu = find_dev(platform_bus, NULL, "3d00000.qcom,kgsl-3d0");
	qkx_phase(3, "GPU lookup returned; looking up watchdog", true);
	watchdog = find_dev(platform_bus, NULL, "17c10000.qcom,wdt");
	usb_core = find_dev(platform_bus, NULL, "a600000.dwc3");
	if (suspend_syncboss)
		syncboss = find_dev(spi_bus, NULL, syncboss_spi);
	if (disconnect_qmp)
		qmp_dev = find_dev(platform_bus, NULL, "c300000.qcom,qmp-aop");
	if (flush_rpmh)
		rpmh_dev = find_dev(platform_bus, NULL,
			"18200000.rsc:rpmh-regulator-mmcxlvl");
	if (flush_rpmh && (!rpmh_flush_fn || !rpmh_dev)) {
		pr_emerg("quest_kexec: flush_rpmh requested but symbol=%d dev=%d; disabling\n",
			 !!rpmh_flush_fn, !!rpmh_dev);
		put_device(rpmh_dev);
		rpmh_dev = NULL;
	}
	/* Layout invariants, before anything changes: struct dwc3 and the
	 * qmp_device mirror each start with a pointer back to their device. */
	if (!gpu || !watchdog || !usb_core || !dev_get_drvdata(usb_core) ||
	    ((struct dwc3 *)dev_get_drvdata(usb_core))->dev != usb_core ||
	    (disconnect_qmp && (!qmp_dev || !dev_get_drvdata(qmp_dev) ||
	     ((struct qkx_qmp_device *)dev_get_drvdata(qmp_dev))->dev != qmp_dev)) ||
	    (suspend_syncboss && (!syncboss || !syncboss->driver ||
	     !syncboss->driver->pm || !syncboss->driver->pm->suspend))) {
		put_device(gpu);
		put_device(watchdog);
		put_device(usb_core);
		put_device(rpmh_dev);
		put_device(syncboss);
		put_device(qmp_dev);
		return -ENODEV;
	}
	qkx_phase(4, "devices found; mapping watchdog if requested", true);
	if (preserve_watchdog) {
		/* The exact seacliff device name above and captured DT identify this
		 * block. Only WDT0_RST is written; timeouts and enable are preserved.
		 */
		wdt_regs = ioremap(0x17c10000, SZ_4K);
		if (!wdt_regs) {
			ret = -ENOMEM;
			goto release_devices;
		}
		qkx_phase(5, "watchdog mapped; reading registers", true);
		pr_emerg("quest_kexec: preserving watchdog en=%x bark=%u bite=%u\n",
			readl_relaxed(wdt_regs + 0x08), readl_relaxed(wdt_regs + 0x10),
			readl_relaxed(wdt_regs + 0x14));
	}
	qkx_phase(6, "preflight complete; next operation freezes userspace", true);
	if (preflight_only == 1) {
		pr_emerg("quest_kexec: preflight-only test complete; returning without shutdown\n");
		ret = 0;
		goto release_devices;
	}
	qkx_phase(7, "acquiring system-sleep lock before freezing userspace", false);
	sleep_lock();
	sleep_locked = true;
	/* This is an irreversible reboot, not suspend. Android autosleep can arm
	 * wakeup checking before blocking on system_transition_mutex, leaving a
	 * stale saved_count that makes the direct freezer abort. Suppress that
	 * suspend-only abort check while holding the system-sleep lock;
	 * freeze_processes still clears pm_abort_suspend itself.
	 * Remember the prior value so an abort restores it exactly rather
	 * than forcing true, and track that we cleared it so the restore runs on
	 * every exit after this point, including a freeze_processes failure (before
	 * froze is set). */
	events_check_was = READ_ONCE(*events_check_enabled);
	events_check_cleared = true;
	WRITE_ONCE(*events_check_enabled, false);
	atomic_set(&qkx_suppress_wakeup_abort, 1);
	wakeup_suppressor = kthread_run(qkx_wakeup_suppressor, NULL,
					"qkx_wakeup_suppress");
	if (IS_ERR(wakeup_suppressor)) {
		ret = PTR_ERR(wakeup_suppressor);
		wakeup_suppressor = NULL;
		atomic_set(&qkx_suppress_wakeup_abort, 0);
		goto release_devices;
	}
	/* Ensure the suppressor has run before freeze_processes clears the flag. */
	while (atomic_read(qkx_pm_abort_suspend) >= 0)
		cpu_relax();
	pr_emerg("quest_kexec: system-sleep lock acquired; wakeup abort check suppressed; freezing userspace\n");
	ret = freeze_users();
	atomic_set(&qkx_suppress_wakeup_abort, 0);
	kthread_stop(wakeup_suppressor);
	wakeup_suppressor = NULL;
	atomic_set(qkx_pm_abort_suspend, 0);
	pr_emerg("quest_kexec: PHASE 08: freeze_processes returned %d\n", ret);
	/* freeze_processes already thaws everything on failure. */
	if (ret) {
		goto release_devices;
	}
	/* From here userspace is frozen and CPUs may enter deep idle. If we abort
	 * after this point, Android's msm_watchdog petter can miss pets (its
	 * cross-CPU ping stalls on a CPU in that window), and a preserved HW
	 * watchdog would bark-reboot a few seconds later. The release path uses
	 * this flag to pet+disarm the watchdog and re-enable wakeup-event checking
	 * before handing control back to Android. */
	froze = true;
	undo.thaw_users = thaw_users;
	/* Userspace handoff (handoff=1): open and check the APK(s), copy the FBE
	 * key into the staged key page, freeze /data, map extents. Runs before
	 * any device is suspended so a refusal unwinds with nothing but a thaw.
	 * qkx_handoff_prepare() unwinds itself on failure (wipe + thaw_super). */
	if (qkx_handoff_enabled()) {
		qkx_phase(81, "preparing userspace handoff; freezes /data", false);
		ret = qkx_handoff_prepare(wdt_regs);
		pr_emerg("quest_kexec: handoff prepare returned %d\n", ret);
		if (ret)
			goto release_devices;
	}
	qkx_phase(9, "calling GPU suspend", false);
	/* Recorded first: a GPU suspend that failed is resumed too. */
	undo.gpu_resume = gpu_resume;
	undo.gpu = gpu;
	ret = gpu_suspend(gpu);
	pr_emerg("quest_kexec: PHASE 10: GPU suspend returned %d\n", ret);
	if (ret)
		goto release_devices;
	if (suspend_syncboss) {
		qkx_phase(10, "suspending Android syncboss SPI streaming", false);
		ret = syncboss->driver->pm->suspend(syncboss);
		pr_emerg("quest_kexec: syncboss suspend returned %d\n", ret);
		if (ret)
			goto release_devices;
		undo.mcu_resume = syncboss->driver->pm->resume;
		undo.mcu = syncboss;
	}
	if (preflight_only >= 2) {
		int resume_ret;
		if (preflight_only == 3)
			ret = qkx_test_cpus();
		resume_ret = qkx_undo_all(&undo, qkx_handoff_abort);
		pr_emerg("quest_kexec: rehearsal restored userspace; GPU resume=%d test=%d\n",
			resume_ret, ret);
		if (!ret)
			ret = resume_ret;
		goto release_devices;
	}
	/* Stop gadget traffic and controller Run/Stop without tearing down the
	 * Qualcomm glue power domain. Full driver unbind hard-resets the board. */
	{
		struct dwc3 *dwc = dev_get_drvdata(usb_core);
		bool in_lpm = qkx_usb_clocks_off(dwc);

		pr_emerg("quest_kexec: DWC3 in_lpm=%d gadget_driver=%s\n",
			in_lpm, dwc->gadget_driver ? "bound" : "none");
		/* Qualcomm defines in_lpm as controller clocks off. The stock
		 * gadget suspend callback starts with unguarded MMIO, which can
		 * hang the CPU in charger-only/no-host operation. Already-low-power
		 * hardware needs no further gadget stop; preserve its power domain.
		 */
		if (in_lpm) {
			qkx_phase(10, "DWC3 already in low power; skipping gadget MMIO", false);
		} else {
			qkx_phase(10, "suspending Android DWC3 gadget", false);
			ret = suspend_dwc3_gadget(dwc);
			pr_emerg("quest_kexec: DWC3 gadget suspend returned %d\n", ret);
			if (ret)
				panic("quest_kexec: DWC3 gadget suspend failed (%d)", ret);
			undo.usb_resume = resume_dwc3_gadget;
			undo.usb_clocks_off = qkx_usb_clocks_off;
			undo.usb = dwc;
		}
	}
	/* With the masters quiesced (no in-flight DMA) optionally hand each
	 * configured apps_smmu stream (bypass_devices) to a non-managing target
	 * kernel by clearing its CB's SCTLR.M. All-or-nothing: if any entry cannot
	 * be applied (device not found, guard refusal, or a rejected flip), every CB
	 * already flipped is restored and the jump aborts before the point of no
	 * return — booting the target with a half-applied set would run DMA against a
	 * stale stock translation and corrupt RAM. */
	if (qkx_bypass_configured()) {
		qkx_phase(101, "applying configured apps_smmu identity-DMA bypass set", false);
		ret = qkx_run_bypass(platform_bus, find_dev, undo.mcu, false);
		pr_emerg("quest_kexec: SMMU bypass set returned %d\n", ret);
		if (ret) {
			pr_emerg("quest_kexec: SMMU bypass set not fully applied; aborting jump\n");
			/* qkx_run_bypass is all-or-nothing: every CB it flipped is already
			 * restored and every serial engine it held released. */
			goto release_devices;
		}
	}

	/* Invoke the driver's complete operation: secure SCM call, disable mutex,
	 * application watchdog, IRQ and timer teardown. No sysfs write is used.
	 */
	if (preserve_watchdog) {
		pr_emerg("quest_kexec: deferring apps-watchdog quiesce until final jump\n");
		ret = 1;
	} else {
		pr_emerg("quest_kexec: disabling secure and application watchdogs\n");
		ret = watchdog_disable(watchdog, NULL, "1", 1);
	}
	if (ret != 1) {
		if (ret >= 0)
			ret = -EIO;
		goto release_devices;
	}
	put_device(usb_core);
	usb_core = NULL;
	if (disconnect_qmp) {
		qkx_phase(109, "cleanly disconnecting Android AOP QMP", false);
		ret = qkx_disconnect_aop_qmp(qmp_dev);
		pr_emerg("quest_kexec: AOP QMP disconnect returned %d\n", ret);
		if (ret)
			panic("quest_kexec: AOP QMP disconnect failed (%d)", ret);
	}
	put_device(qmp_dev);
	qmp_dev = NULL;
	put_device(gpu);
	put_device(watchdog);
	/* Match kernel_kexec(): advertise kexec before device shutdown so PCI
	 * and any other kexec-aware shutdown callbacks choose the right path. */
	if (kexec_progress)
		WRITE_ONCE(*kexec_progress, true);
	qkx_phase(11, "calling kernel_restart_prepare; irreversible shutdown", false);
	prepare(NULL);
	qkx_phase(12, "device shutdown returned; migrating to CPU0", false);
	migrate();
	/* migrate_to_reboot_cpu() disables hotplug; native kernel_kexec()
	 * reenables it immediately before machine_shutdown(). */
	hotplug_enable();
	/* freeze_secondary_cpus() rechecks pm_wakeup_pending() per CPU; a late
	 * wake IRQ during device shutdown would abort it and force a panic.
	 * events_check_enabled=false kills the count-mismatch half of the check;
	 * the other half is pm_abort_suspend>0, which pm_system_wakeup()'s
	 * atomic_inc() can re-arm from a wake IRQ at any point across the per-CPU
	 * freeze loop. A one-shot clear to 0 races that: freeze_secondary_cpus()
	 * takes the secondaries down one at a time, so any IRQ landing mid-loop
	 * trips the next check (the "native CPU shutdown failed" panic). A concurrent
	 * suppressor kthread can't help here the way it does for freeze_processes,
	 * because machine_shutdown() takes the other CPUs offline. Instead seed a
	 * large negative margin (same value qkx_wakeup_suppressor uses): any
	 * realistic number of wake-IRQ increments during the freeze stays <= 0, so
	 * pm_wakeup_pending() keeps returning false. Past this point we either jump
	 * (never return) or panic below, so the margin needs no later cleanup. */
	WRITE_ONCE(*events_check_enabled, false);
	atomic_set(qkx_pm_abort_suspend, -1000000);
	qkx_phase(13, "calling native machine_shutdown", false);
	shutdown_cpus();
	qkx_phase(14, "native machine_shutdown returned", false);
	if (num_online_cpus() != 1 || stuck()) {
		/* Should not happen now the margin is seeded; if it ever does, name
		 * the wake source that beat it so the next failure is diagnosable. */
		pr_emerg("quest_kexec: CPU freeze failed: online=%u pm_abort_suspend=%d events_check_enabled=%d\n",
			 num_online_cpus(), atomic_read(qkx_pm_abort_suspend),
			 READ_ONCE(*events_check_enabled));
		if (get_wakeup_sources) {
			char wsbuf[256] = "";

			get_wakeup_sources(wsbuf, sizeof(wsbuf));
			pr_emerg("quest_kexec: %s\n", wsbuf);
		}
		panic("quest_kexec: native CPU shutdown failed");
	}
	if (rpmh_dev) {
		int rpmh_ret;

		/* qkx: mirror system_pm.c's system_sleep_enter(), which flushes
		 * every cached RPMh vote to the RSC's sleep/wake TCS banks before
		 * the last CPU stops running. A normal Android reboot never needs
		 * this (a real SoC reset re-inits the RSC hardware via PSHOLD/PBL
		 * before the new kernel boots); our kexec never resets the RSC at
		 * all, so without this the hardware is left holding whatever
		 * active-set state the dying kernel had, which is suspected to
		 * cause the intermittent post-kexec RPMh/SPMI stalls seen across
		 * runs. rpmh_flush() is a no-op if nothing is dirty.
		 */
		qkx_phase(140, "flushing RPMh votes to RSC before final jump", false);
		rpmh_ret = rpmh_flush_fn(rpmh_dev);
		pr_emerg("quest_kexec: rpmh_flush returned %d\n", rpmh_ret);
		qkx_phase(141, "rpmh_flush returned", false);
		put_device(rpmh_dev);
		rpmh_dev = NULL;
	}
	if (post_shutdown_probe) {
		qkx_phase(16, "post-shutdown physical scratch probe begins", false);
		msleep(50);
		ret = qkx_test_transition();
		pr_emerg("quest_kexec: PHASE 17: post-shutdown physical scratch result=%d\n", ret);
		msleep(50);
		if (ret)
			panic("quest_kexec: post-shutdown scratch probe failed (%d)", ret);
		/* Probe appended a return stub; restore the production code image. */
		memset(code_page, 0, PAGE_SIZE);
		memcpy(code_page, qkx_reloc_start, qkx_reloc_end - qkx_reloc_start);
	}
	if (wdt_regs) {
		if (watchdog_recovery) {
			/* Retain the normal 12/15-second watchdog for this diagnostic
			 * attempt so a warm reset preserves the early-entry RAM marker.
			 */
			writel_relaxed(1, wdt_regs + 0x04);
			mb();
			pr_emerg("quest_kexec: apps watchdog armed for diagnostic recovery; EN=%x\n",
				 readl_relaxed(wdt_regs + 0x08));
		} else {
			/* Stop the apps watchdog while normal mappings and USB diagnostics
			 * are still available. The target watchdog probe re-enables it.
			 */
			writel_relaxed(0, wdt_regs + 0x08);
			mb();
			pr_emerg("quest_kexec: apps watchdog quiesced; EN readback=%x\n",
				 readl_relaxed(wdt_regs + 0x08));
		}
	}
	qkx_qup_final();
	qkx_phase(15, "single CPU; flushing payload and entering physical trampoline", false);
	if (watchdog_control) {
		/* Second calibration point: exactly twice the first control's ticks. */
		writel_relaxed(0, wdt_regs + 0x08);
		mb();
		writel_relaxed(622535, wdt_regs + 0x10);
		writel_relaxed(655300, wdt_regs + 0x14);
		writel_relaxed(3, wdt_regs + 0x08);
		writel_relaxed(1, wdt_regs + 0x04);
		mb();
		pr_emerg("quest_kexec: watchdog timing control armed; spinning\n");
		local_irq_disable();
		for (;;)
			cpu_relax();
	}
	/* Let the direct USB reader observe CPU7 completion and this checkpoint
	 * before interrupts are masked. This is not an acknowledgment protocol.
	 */
	msleep(50);
	local_irq_disable();
	preempt_disable();
	/* Everything the physical code reads must be clean to PoC. */
	for (i = 0; i < nr_owned; i++)
		__flush_dcache_area(page_address(owned[i]), PAGE_SIZE);
	__flush_icache_range((unsigned long)code_page, (unsigned long)code_page + PAGE_SIZE);
	qkx_enter(virt_to_phys(pgd_page), virt_to_phys(code_page),
		virt_to_phys(first_desc), QKX_ENTRY, QKX_DTB);
release_devices:
	/* Idempotent: re-enables runtime PM on any serial engine the bypass
	 * check held (normally already done where the bypass refused). */
	qkx_qup_release();
	/* Every exit's way back: what this run stopped is started again, /data
	 * and userspace last. Nothing to undo before the freeze or after a
	 * rehearsal. */
	qkx_undo_all(&undo, qkx_handoff_abort);
	if (wakeup_suppressor) {
		atomic_set(&qkx_suppress_wakeup_abort, 0);
		kthread_stop(wakeup_suppressor);
		atomic_set(qkx_pm_abort_suspend, 0);
	}
	if (sleep_locked)
		sleep_unlock();
	/* Restore wakeup-event checking to its prior value on every
	 * exit after we cleared it (including a freeze_processes failure, where froze
	 * is not set), rather than forcing it true or only in the froze path. */
	if (events_check_cleared)
		WRITE_ONCE(*events_check_enabled, events_check_was);
	/* Post-freeze abort recovery (pet-only). We entered the frozen/deep-
	 * idle window, so Android's watchdog petter may have missed pets. PET the
	 * preserved HW apps-watchdog but LEAVE IT ARMED:
	 *   - a transient petter stall gets a fresh ~12 s bark window and recovers,
	 *     the same end state as disarming;
	 *   - a genuine CPU wedge (a CPU that never answered the stop IPI) still
	 *     barks ~12-15 s later, which resets a truly sick
	 *     Android automatically AND leaves a pstore trace — strictly better than
	 *     an indefinite silent hang. The bark dump also names the wedged CPUs, so
	 *     no loader-side ping diagnostic is needed (and a module-resident ping
	 *     would be a use-after-free once the module is freed).
	 * (A successful jump never reaches here; qkx_enter does not return.) */
	if (froze && wdt_regs) {
		writel_relaxed(1, wdt_regs + 0x04);	/* WDT0_RST: reset bark counter */
		mb();
		pr_emerg("quest_kexec: abort unwind: petted preserved apps-watchdog (left armed); EN=%x\n",
			 readl_relaxed(wdt_regs + 0x08));
	}
	if (wdt_regs)
		iounmap(wdt_regs);
	put_device(gpu);
	put_device(watchdog);
	put_device(usb_core);
	put_device(rpmh_dev);
	put_device(syncboss);
	put_device(qmp_dev);
	return ret;
}

/* The 8 APSS core-hang config registers, and the exact pre-modification
 * values captured by qkx_core_hang_configure so qkx_core_hang_restore writes back
 * precisely what was there rather than a reconstructed value. */
static const phys_addr_t qkx_core_hang_cfg[] = {
	0x18000060, 0x18010060, 0x18020060, 0x18030060,
	0x18040060, 0x18050060, 0x18060060, 0x18070060,
};
static u32 qkx_core_hang_orig[ARRAY_SIZE(qkx_core_hang_cfg)];
static bool qkx_core_hang_saved;

static int qkx_core_hang_configure(void)
{
	u32 (*secure_read)(phys_addr_t) = (void *)lookup("scm_io_read");
	int (*secure_write)(phys_addr_t, u32) = (void *)lookup("scm_io_write");
	unsigned int i;

	if (!secure_read || (core_hang_control == 2 && !secure_write))
		return -ENOENT;
	/* Snapshot every register's exact original BEFORE modifying
	 * any, and publish the snapshot. Then even a mid-loop write failure leaves a
	 * complete, correct set of originals for qkx_core_hang_restore to undo. */
	for (i = 0; i < ARRAY_SIZE(qkx_core_hang_cfg); i++)
		qkx_core_hang_orig[i] = secure_read(qkx_core_hang_cfg[i]);
	qkx_core_hang_saved = true;
	for (i = 0; i < ARRAY_SIZE(qkx_core_hang_cfg); i++) {
		u32 before = qkx_core_hang_orig[i];
		int ret = 0;
		u32 after = before;

		if (core_hang_control == 2 && (before & BIT(1))) {
			ret = secure_write(qkx_core_hang_cfg[i], before & ~BIT(1));
			after = secure_read(qkx_core_hang_cfg[i]);
		}
		pr_emerg("quest_kexec: core-hang cpu%u config=%pa before=%08x after=%08x write=%d\n",
			i, &qkx_core_hang_cfg[i], before, after, ret);
		if (ret || (core_hang_control == 2 && (after & BIT(1))))
			return ret ? ret : -EIO;
	}
	return 0;
}

/* Re-arm the APSS core-hang detection that core_hang_control==2 disabled, so a
 * run that hands control back to Android (any abort or a preflight/rehearsal
 * return) leaves core-hang as we found it. A successful jump never returns here,
 * so the target still boots with it disabled, as intended. This does not by
 * itself fix the watchdog bark (that is the HW apps-watchdog, handled in the
 * execute unwind) — it is state hygiene. Restore the exact captured original
 * per register, only where we changed it, rather than reconstructing the value. */
static void qkx_core_hang_restore(void)
{
	int (*secure_write)(phys_addr_t, u32) = (void *)lookup("scm_io_write");
	u32 (*secure_read)(phys_addr_t) = (void *)lookup("scm_io_read");
	unsigned int i;

	if (!qkx_core_hang_saved || !secure_write)
		return;
	for (i = 0; i < ARRAY_SIZE(qkx_core_hang_cfg); i++) {
		u32 now = secure_read ? secure_read(qkx_core_hang_cfg[i]) : 0;
		int ret;

		if (now == qkx_core_hang_orig[i])
			continue;	/* unchanged (or already restored) */
		ret = secure_write(qkx_core_hang_cfg[i], qkx_core_hang_orig[i]);
		pr_emerg("quest_kexec: core-hang restore cpu%u %08x->%08x ret=%d\n",
			 i, now, qkx_core_hang_orig[i], ret);
	}
}

static int qkx_secure_watchdog_configure(void)
{
	int (*available)(u32, u32) = (void *)lookup("scm_is_call_available");
	int (*call)(u32, struct scm_desc *) = (void *)lookup("scm_call2");
	struct scm_desc desc = { };
	int avail, ret;

	if (!available || !call)
		return -ENOENT;
	avail = available(SCM_SVC_BOOT, 0x7);
	pr_emerg("quest_kexec: secure-watchdog disable SCM availability=%d\n", avail);
	if (secure_watchdog_control != 2)
		return avail < 0 ? avail : 0;

	/* This firmware rejects the downstream driver's one-argument value 1.
	 * Probe the older no-argument and one-argument-zero ABIs in that order.
	 */
	desc.arginfo = SCM_ARGS(0);
	ret = call(SCM_SIP_FNID(SCM_SVC_BOOT, 0x7), &desc);
	pr_emerg("quest_kexec: secure-watchdog disable noarg ret=%d secure=%llx/%llx/%llx\n",
		ret, desc.ret[0], desc.ret[1], desc.ret[2]);
	if (!ret)
		return 0;
	memset(&desc, 0, sizeof(desc));
	desc.arginfo = SCM_ARGS(1);
	desc.args[0] = 0;
	ret = call(SCM_SIP_FNID(SCM_SVC_BOOT, 0x7), &desc);
	pr_emerg("quest_kexec: secure-watchdog disable arg0 ret=%d secure=%llx/%llx/%llx\n",
		ret, desc.ret[0], desc.ret[1], desc.ret[2]);
	return ret;
}

/* The selfcheck groups the requested parameters rely on. */
static u32 qkx_mode_groups(void)
{
	u32 g = QKX_G_ALL;

	if (!bypass_resolve_only && !qkx_handoff_selftest_requested() && !warm_reset_test)
		g |= QKX_G_STAGE;
	if (execute)
		g |= QKX_G_EXEC;
	if (disconnect_qmp)
		g |= QKX_G_QMP;
	if (qkx_bypass_configured())
		g |= QKX_G_BYPASS;
	if (suspend_syncboss)
		g |= QKX_G_SYNCBOSS;
	if (flush_rpmh)
		g |= QKX_G_RPMH;
	if (test_cpus || preflight_only == 3)
		g |= QKX_G_CPUTEST;
	if (core_hang_control || secure_watchdog_control)
		g |= QKX_G_SCM;
	if (warm_reset_test)
		g |= QKX_G_WARM;
	if (qkx_handoff_enabled() || qkx_handoff_selftest_requested())
		g |= QKX_G_HANDOFF;
	return g;
}

static int __init qkx_init(void)
{
	struct file *kf = NULL, *rf = NULL, *df = NULL;
	u8 kh[64], dh[40];
	u64 ksize, rsize, dsize, image_size, flags, image_limit, dtb_limit;
	loff_t pos = 0;
	int ret;
	/* Handoff regions: metadata ends where the initrd starts; the key page is
	 * the last page of the window and of the (handoff-shrunk) DTB slot. */
	BUILD_BUG_ON(QKX_HANDOFF_META_PA + QKX_HANDOFF_META_SIZE != QKX_INITRD);
	BUILD_BUG_ON(QKX_INITRD + SZ_2M != QKX_DTB);
	BUILD_BUG_ON(QKX_HANDOFF_KEYS_PA + QKX_HANDOFF_KEYS_SIZE != QKX_HI);
	BUILD_BUG_ON(QKX_DTB + SZ_2M != QKX_HI);
	if (test_cpus > 2 || preflight_only > 3 || core_hang_control > 2 ||
	    secure_watchdog_control > 2 || phase_delay_ms > 5000 ||
	    (preflight_only && !execute) || (post_shutdown_probe && !execute) ||
	    (watchdog_recovery && (!execute || !preserve_watchdog)) ||
	    (watchdog_control && !watchdog_recovery) ||
	    (bypass_devices && *bypass_devices && !execute && !bypass_resolve_only) ||
	    (bypass_resolve_only && execute) ||
	    (bypass_resolve_only && !qkx_bypass_configured()))
		return -EINVAL;
	/* A failed watchdog disable returns to Android after the bypass, whose
	 * streams nothing restores by then: only the path that defers it. */
	if (execute && qkx_bypass_configured() && !preserve_watchdog) {
		pr_err("quest_kexec: bypass_devices needs preserve_watchdog=1\n");
		return -EINVAL;
	}
	if ((execute && (test_transition || test_cpus)) || (test_transition && test_cpus))
		return -EINVAL;
	/* Parse-validate bypass_devices up front (count/dedup) so a malformed or
	 * oversized list fails at insmod; the device resolution + guards run at
	 * execute. */
	if (qkx_bypass_configured()) {
		struct qkx_bypass_stream tmp[QKX_BYPASS_MAX];
		char *copy = kstrdup(bypass_devices, GFP_KERNEL);

		if (!copy)
			return -ENOMEM;
		ret = qkx_parse_bypass(copy, tmp, QKX_BYPASS_MAX);
		kfree(copy);
		if (ret < 0)
			return ret;
		if (ret == 0)	/* non-empty but no valid entries */
			return -EINVAL;
	}
	if (test_full_copy && (execute || test_transition || test_cpus))
		return -EINVAL;
	ret = qkx_handoff_check_params(execute);
	if (ret)
		return ret;
	/* The post-shutdown probe allocates after /data would be frozen. */
	if (qkx_handoff_enabled() && post_shutdown_probe)
		return -EINVAL;
#ifndef QKX_ENABLE_EXPERIMENTAL_JUMP
	if (execute) {
		pr_err("quest_kexec: jump disabled in this staging build; board shutdown is unvalidated\n");
		return -EOPNOTSUPP;
	}
#endif
	if (!of_machine_is_compatible("qcom,kona"))
		return -ENODEV;
	ret = qkx_resolve();
	if (ret)
		return ret;
	/* Before anything is opened, staged or touched: does this kernel match
	 * what the requested mode relies on beyond the CRC-checked imports? */
	{
		static const struct qkx_layout *const tables[] = {
			qkx_loader_layout, qkx_smmu_layout, qkx_handoff_layout,
		};
		const size_t counts[] = {
			qkx_loader_layout_n, ARRAY_SIZE(qkx_smmu_layout), qkx_handoff_layout_n,
		};

		ret = qkx_selfcheck(qkx_mode_groups(), tables, counts, ARRAY_SIZE(tables));
		if (!ret && execute)
			ret = qkx_preflight();
		/* A launch that needs its volume learns here, before anything
		 * changes, when the volume would not go along; so does one whose
		 * /data this loader cannot hand over. */
		if (!ret && selfcheck_only && qkx_handoff_enabled())
			ret = qkx_handoff_volume_precheck();
		if (!ret && selfcheck_only && qkx_handoff_enabled())
			ret = qkx_handoff_precheck();
		pr_emerg("quest_kexec: selfcheck returned %d\n", ret);
		if (ret)
			return ret;
		if (selfcheck_only)
			return -ECANCELED;
	}
	if (bypass_resolve_only) {
		/* Dry run: resolve every bypass_devices entry read-only and log it, with
		 * no CB write, no staging and no jump. insmod success = all resolved
		 * (read dmesg, then rmmod); failure = a stream did not resolve. */
		struct bus_type *platform_bus = (void *)lookup("platform_bus_type");
		qkx_find_dev_fn find_dev = (void *)lookup("bus_find_device_by_name");

		if (!platform_bus || !find_dev)
			return -ENOENT;
		ret = qkx_run_bypass(platform_bus, find_dev, NULL, true);
		pr_emerg("quest_kexec: bypass_resolve_only dry run returned %d; no CB write, no jump\n",
			 ret);
		return ret;
	}
	if (qkx_handoff_selftest_requested()) {
		/* Key self-test dry run: one read-only raw block read, no staging, no jump.
		 * insmod success = test ran (read the match line), then rmmod. */
		ret = qkx_handoff_selftest();
		pr_emerg("quest_kexec: key_selftest returned %d; nothing staged\n", ret);
		return ret;
	}
	if (warm_reset_test) {
		bool *force_warm = (void *)lookup("force_warm_reboot");
		void (*restart)(char *) = (void *)lookup("machine_restart");

		if (!force_warm || !restart)
			return -ENOENT;
		WRITE_ONCE(*force_warm, true);
		pr_emerg("quest_kexec: forcing Qualcomm warm-reset calibration now\n");
		msleep(100);
		restart(NULL);
		return -EIO;
	}
	/* Host prepare_boot.py also rejects nested reserved iomem regions. */
	ret = qkx_check_window();
	if (ret)
		return ret;
	/* From here every return to Android goes through `restore`: a partial
	 * core-hang configure is undone too. */
	if (core_hang_control) {
		ret = qkx_core_hang_configure();
		if (ret)
			goto restore;
	}
	if (secure_watchdog_control) {
		ret = qkx_secure_watchdog_configure();
		if (ret)
			goto restore;
	}
	ret = -ENOMEM;
	owned = vzalloc(QKX_MAX_PAGES * sizeof(*owned));
	if (!owned)
		goto restore;
	kf = qkx_open(image);
	if (IS_ERR(kf)) { ret = PTR_ERR(kf); kf = NULL; goto out; }
	rf = qkx_open(initrd);
	if (IS_ERR(rf)) { ret = PTR_ERR(rf); rf = NULL; goto out; }
	df = qkx_open(dtb);
	if (IS_ERR(df)) { ret = PTR_ERR(df); df = NULL; goto out; }
	ksize = i_size_read(file_inode(kf));
	rsize = i_size_read(file_inode(rf));
	dsize = i_size_read(file_inode(df));
	/* With handoff the metadata region sits right below the initrd and the
	 * key page at the top of the DTB slot; tighten both bounds to match. */
	image_limit = qkx_handoff_enabled() ? QKX_HANDOFF_META_PA : QKX_INITRD;
	dtb_limit = qkx_handoff_enabled() ? SZ_2M - PAGE_SIZE : SZ_2M;
	ret = -EINVAL;
	if (ksize < sizeof(kh) || !rsize || rsize > SZ_2M || dsize < sizeof(dh) || dsize > dtb_limit)
		goto out;
	ret = qkx_read(kf, kh, sizeof(kh), &pos);
	if (ret)
		goto out;
	image_size = get_unaligned_le64(kh + 16);
	flags = get_unaligned_le64(kh + 24);
	ret = -EINVAL;
	if (memcmp(kh + 56, "ARM\x64", 4) || get_unaligned_le64(kh + 8) != kernel_text_offset ||
	    kernel_text_offset >= image_limit - QKX_LO ||
	    image_size < ksize || image_size > image_limit - QKX_ENTRY ||
	    (flags & 1) || !(flags & 8) || ((flags & 6) != 0 && (flags & 6) != 2))
		goto out;
	pos = 0;
	ret = qkx_read(df, dh, sizeof(dh), &pos);
	if (ret)
		goto out;
	ret = -EINVAL;
	if (get_unaligned_be32(dh) != 0xd00dfeed || get_unaligned_be32(dh + 4) != dsize)
		goto out;
	ret = qkx_stage(kf, QKX_ENTRY, ksize, PAGE_ALIGN(image_size));
	if (!ret)
		ret = qkx_stage(rf, QKX_INITRD, rsize, PAGE_ALIGN(rsize));
	if (!ret)
		ret = qkx_stage(df, QKX_DTB, dsize, PAGE_ALIGN(dsize));
	if (!ret)
		ret = qkx_handoff_stage();
	if (!ret)
		ret = qkx_identity_map();
out:
	if (kf) filp_close(kf, NULL);
	if (rf) filp_close(rf, NULL);
	if (df) filp_close(df, NULL);
	if (!ret) {
		pr_info("quest_kexec: staged %u copy pages, %u allocations; entry=%llx dtb=%llx; execute=%u\n",
			nr_copies, nr_owned, QKX_ENTRY, QKX_DTB, execute);
		if (test_transition)
			ret = qkx_test_transition();
		if (test_full_copy)
			ret = qkx_test_full_copy();
		if (test_cpus)
			ret = qkx_test_cpus();
#ifdef QKX_ENABLE_EXPERIMENTAL_JUMP
		if (execute) {
			qkx_phase(0, "entering execute path; resolving shutdown symbols", true);
			ret = qkx_execute();
		}
#endif
	}
	if (ret) {
		pr_err("quest_kexec: staging/validation failed: %d\n", ret);
		qkx_release();
	}
restore:
	/* Reaching here means we are returning to Android (a successful jump never
	 * returns). If core_hang_control==2 disabled core-hang detection above,
	 * re-arm it so Android is handed back the state it started with. */
	if (core_hang_control == 2)
		qkx_core_hang_restore();
	return ret;
}

static void __exit qkx_exit(void)
{
	qkx_release();
	pr_info("quest_kexec: unloaded; staging memory released\n");
}
module_init(qkx_init);
module_exit(qkx_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Experimental Meta Quest (Kona) ARM64 kexec staging and EL1 transition");
