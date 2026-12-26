/* SPDX-License-Identifier: GPL-2.0 */
/* Loader internals shared between loader.c, handoff.c and selfcheck.c (one
 * module). ion_secmap.c includes selfcheck.c too. */
#ifndef QKX_INTERNAL_H
#define QKX_INTERNAL_H

#include <linux/fs.h>
#include <linux/types.h>

/* Destination flag in a copy descriptor: the relocation stub zeroes the source
 * page after copying it and invalidates its cache lines. Destinations are
 * page-aligned, so bit 0 is free. */
#define QKX_WIPE 0x1ULL

extern unsigned long (*qkx_lookup)(const char *);
void *qkx_page(void);
int qkx_add(void *source, u64 dest);
struct file *qkx_open(const char *path);
int qkx_read(struct file *f, void *buf, size_t size, loff_t *pos);

/* handoff.c */
bool qkx_handoff_enabled(void);
bool qkx_handoff_selftest_requested(void);
int qkx_handoff_check_params(bool execute);
int qkx_handoff_volume_precheck(void);
int qkx_handoff_precheck(void);
int qkx_handoff_stage(void);
int qkx_handoff_prepare(void __iomem *wdt);
void qkx_handoff_abort(void);
void qkx_handoff_release(void);
int qkx_handoff_selftest(void);

/* selfcheck.c: what the running kernel must match (see there). A mode's
 * groups decide which names and layouts are checked. */
#define QKX_G_ALL	0x001	/* always */
#define QKX_G_STAGE	0x002	/* staging (every mode that stages) */
#define QKX_G_EXEC	0x004	/* execute=1 */
#define QKX_G_QMP	0x008	/* disconnect_qmp=1 */
#define QKX_G_BYPASS	0x010	/* bypass_devices= */
#define QKX_G_SYNCBOSS	0x020	/* suspend_syncboss=1 */
#define QKX_G_RPMH	0x040	/* flush_rpmh=1 */
#define QKX_G_CPUTEST	0x080	/* test_cpus=, preflight_only=3 */
#define QKX_G_SCM	0x100	/* core_hang_control=, secure_watchdog_control= */
#define QKX_G_WARM	0x200	/* warm_reset_test=1 */
#define QKX_G_HANDOFF	0x400	/* handoff=1, key_selftest=1 */
#define QKX_G_SECMAP	0x800	/* ion_secmap.ko */

/* Why a check refuses, in one line the app shows: what was checked, what this
 * kernel has and what the module expects. */
#define qkx_refuse(fmt, ...) \
	pr_emerg("quest_kexec: selfcheck: refused: " fmt "\n", ##__VA_ARGS__)

struct qkx_layout {
	const char *type;	/* BTF struct/union name (the kernel's, also for a mirror) */
	const char *member;	/* member name, or the enumerator name */
	u32 offset;		/* byte offset compiled in, or the enum value */
	u32 size;		/* member size compiled in; 0 = not checked */
	u32 groups;
	bool is_enum;
};

#define QKX_FIELD(g, tag, ctype, m) { .type = tag, .member = #m, \
	.offset = offsetof(ctype, m), .size = sizeof(((ctype *)0)->m), .groups = (g) }
#define QKX_FIELD_NOSIZE(g, tag, ctype, m) { .type = tag, .member = #m, \
	.offset = offsetof(ctype, m), .groups = (g) }
#define QKX_ENUM(g, e) { .member = #e, .offset = (e), .groups = (g), .is_enum = true }

extern const struct qkx_layout qkx_loader_layout[];
extern const size_t qkx_loader_layout_n;
extern const struct qkx_layout qkx_handoff_layout[];
extern const size_t qkx_handoff_layout_n;
int qkx_selfcheck(u32 groups, const struct qkx_layout *const *tables, const size_t *counts,
		  unsigned int n_tables);

#endif
