// SPDX-License-Identifier: GPL-2.0
/*
 * Kernel compatibility self-check. Runs at insmod, right after the module
 * parameters are validated and before anything is opened, staged, frozen,
 * suspended or written.
 *
 * The kernel's module loader checks the CRC of every exported symbol this
 * module imports (CONFIG_MODVERSIONS), which covers the types reachable from
 * those prototypes. It does not check what the module reaches outside that
 * interface: functions and data resolved by name through kallsyms, and the
 * private structure layouts compiled in from the kernel source (dwc3, fscrypt,
 * f2fs, dm-default-key, msm_qmp, arm-smmu). This file checks those, so that one
 * binary can run on every kernel build that shares its CRCs and refuses on any
 * build where one of its assumptions does not hold.
 *
 *  1. Names: every name the requested mode resolves exists exactly once among
 *     the kernel's own symbols (a symbol of the same name in a module does not
 *     count, but a second one in the kernel refuses), at a symbol start,
 *     functions inside kernel text, data outside it and at least as large as
 *     what the module reads there.
 *  2. Layouts and prototypes from the running kernel's own BTF
 *     (/sys/kernel/btf/vmlinux), when it has one: every private field the mode
 *     uses sits at the offset and has the size compiled into this module, every
 *     private enum constant has the compiled value, and every resolved function
 *     has the expected prototype.
 *  3. Release list: kernel releases whose published source was checked to give
 *     exactly this module's code and layouts. It only stands in for what BTF
 *     cannot show.
 *
 * Verdict: any mismatch refuses (-EPROTO). Anything not verified (no BTF, or a
 * type or function BTF does not describe) is accepted only on a listed release,
 * else refused (-ENODEV). The checks only read: kernel memory through
 * kallsyms and the read-only BTF file.
 */
#include <linux/ctype.h>
#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/key-type.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/vmalloc.h>
#include "qkx_internal.h"

#define QKX_BTF_PATH "/sys/kernel/btf/vmlinux"
#define QKX_BTF_MAX (64U << 20)
#define QKX_SIG_LEN 192
#define QKX_BANNER_MAX 512

/* Releases whose published source builds exactly this module's code, CRCs and
 * private layouts, up to "-g" (Meta's 12-hex build hash is not published):
 * qkx_releases.h, written per kernel group by the build from groups.json. */
static const char *const qkx_known_releases[] = {
#include "qkx_releases.h"
};

/* ---- names resolved through kallsyms ---------------------------------- */

#define QKX_TEXT 0
#define QKX_DATA 1

struct qkx_sym {
	const char *name;
	u32 groups;		/* checked when the mode needs any of these */
	u8 kind;		/* QKX_TEXT or QKX_DATA */
	bool optional;		/* the code copes with a missing symbol */
	u32 min_size;		/* data: bytes the module reads there */
	const char *sig;	/* text: prototype in qkx_btf_sig() form */
};

#define T(n, g, s) { .name = n, .groups = (g), .kind = QKX_TEXT, .sig = s }
#define TO(n, g, s) { .name = n, .groups = (g), .kind = QKX_TEXT, .optional = true, .sig = s }
#define D(n, g, sz) { .name = n, .groups = (g), .kind = QKX_DATA, .min_size = (sz) }
#define DO(n, g, sz) { .name = n, .groups = (g), .kind = QKX_DATA, .optional = true, .min_size = (sz) }

static const struct qkx_sym qkx_syms[] = {
	T("kallsyms_lookup_name", QKX_G_ALL, "unsigned long(char*)"),
	T("kallsyms_on_each_symbol", QKX_G_ALL, "int(fn*,void*)"),
	T("kallsyms_lookup_size_offset", QKX_G_ALL, "int(unsigned long,unsigned long*,unsigned long*)"),
	D("linux_banner", QKX_G_ALL, 16),
	T("walk_system_ram_res", QKX_G_STAGE, "int(u64,u64,void*,fn*)"),
	/* execute=1 */
	T("kernel_restart_prepare", QKX_G_EXEC, "void(char*)"),
	T("migrate_to_reboot_cpu", QKX_G_EXEC, "void()"),
	T("cpu_hotplug_enable", QKX_G_EXEC, "void()"),
	T("machine_shutdown", QKX_G_EXEC, "void()"),
	DO("kexec_in_progress", QKX_G_EXEC, sizeof(bool)),
	T("cpus_are_stuck_in_kernel", QKX_G_EXEC, "bool()"),
	D("__boot_cpu_mode", QKX_G_EXEC, 2 * sizeof(u32)),
	T("freeze_processes", QKX_G_EXEC, "int()"),
	T("thaw_processes", QKX_G_EXEC, "void()"),
	T("lock_system_sleep", QKX_G_EXEC, "void()"),
	T("unlock_system_sleep", QKX_G_EXEC, "void()"),
	D("events_check_enabled", QKX_G_EXEC, sizeof(bool)),
	D("pm_abort_suspend", QKX_G_EXEC, sizeof(atomic_t)),
	T("adreno_pm_suspend", QKX_G_EXEC, "int(struct device*)"),
	T("adreno_pm_resume", QKX_G_EXEC, "int(struct device*)"),
	T("wdog_disable_set", QKX_G_EXEC,
	  "ssize_t(struct device*,struct device_attribute*,char*,size_t)"),
	D("platform_bus_type", QKX_G_EXEC | QKX_G_BYPASS, sizeof(struct bus_type)),
	T("bus_find_device_by_name", QKX_G_EXEC | QKX_G_BYPASS,
	  "struct device*(struct bus_type*,struct device*,char*)"),
	/* bypass_devices=: the serial-engine check on a QUP wrapper's stream */
	T("bus_for_each_dev", QKX_G_BYPASS, "int(struct bus_type*,struct device*,void*,fn*)"),
	T("of_find_property", QKX_G_BYPASS, "struct property*(struct device_node*,char*,int*)"),
	T("of_device_is_compatible", QKX_G_BYPASS, "int(struct device_node*,char*)"),
	T("__pm_runtime_disable", QKX_G_BYPASS, "void(struct device*,bool)"),
	T("pm_runtime_enable", QKX_G_BYPASS, "void(struct device*)"),
	T("__pm_runtime_suspend", QKX_G_BYPASS, "int(struct device*,int)"),
	T("get_device", QKX_G_BYPASS, "struct device*(struct device*)"),
	T("dwc3_gadget_suspend", QKX_G_EXEC, "int(struct dwc3*)"),
	T("dwc3_gadget_resume", QKX_G_EXEC, "int(struct dwc3*)"),
	TO("pm_get_active_wakeup_sources", QKX_G_EXEC, "void(char*,size_t)"),
	D("spi_bus_type", QKX_G_SYNCBOSS, sizeof(struct bus_type)),
	TO("rpmh_flush", QKX_G_RPMH, "int(struct device*)"),
	T("qmp_shutdown", QKX_G_QMP, "void(struct mbox_chan*)"),
	T("send_irq", QKX_G_QMP, "void(struct qmp_device*)"),
	/* test and diagnostic modes */
	T("freeze_secondary_cpus", QKX_G_CPUTEST, "int(int)"),
	T("enable_nonboot_cpus", QKX_G_CPUTEST, "void()"),
	T("cpu_down", QKX_G_CPUTEST, "int(unsigned int)"),
	T("cpu_up", QKX_G_CPUTEST, "int(unsigned int)"),
	T("set_cpus_allowed_ptr", QKX_G_CPUTEST, "int(struct task_struct*,struct cpumask*)"),
	T("scm_io_read", QKX_G_SCM, "u32(phys_addr_t)"),
	T("scm_io_write", QKX_G_SCM, "int(phys_addr_t,u32)"),
	T("scm_is_call_available", QKX_G_SCM, "int(u32,u32)"),
	T("scm_call2", QKX_G_SCM, "int(u32,struct scm_desc*)"),
	D("force_warm_reboot", QKX_G_WARM, sizeof(bool)),
	T("machine_restart", QKX_G_WARM, "void(char*)"),
	/* handoff=1 / key_selftest=1 */
	T("fscrypt_find_master_key", QKX_G_HANDOFF,
	  "struct key*(struct super_block*,struct fscrypt_key_specifier*)"),
	D("key_type_fscrypt", QKX_G_HANDOFF, sizeof(struct key_type)),
	T("dm_get_md", QKX_G_HANDOFF, "struct mapped_device*(dev_t)"),
	T("dm_get_live_table", QKX_G_HANDOFF, "struct dm_table*(struct mapped_device*,int*)"),
	T("dm_put_live_table", QKX_G_HANDOFF, "void(struct mapped_device*,int)"),
	T("dm_table_get_num_targets", QKX_G_HANDOFF, "unsigned int(struct dm_table*)"),
	T("dm_table_get_target", QKX_G_HANDOFF, "struct dm_target*(struct dm_table*,unsigned int)"),
	T("dm_put", QKX_G_HANDOFF, "void(struct mapped_device*)"),
	/* ion_secmap.ko */
	D("kgsl_driver", QKX_G_SECMAP, sizeof(void *)),
	DO("kgsl_secure_guard_page", QKX_G_SECMAP, sizeof(void *)),
};

#undef T
#undef TO
#undef D
#undef DO

struct qkx_count {
	u32 groups;
	u32 n[ARRAY_SIZE(qkx_syms)];
	unsigned long addr[ARRAY_SIZE(qkx_syms)];
};

static int qkx_count_cb(void *data, const char *name, struct module *mod, unsigned long addr)
{
	struct qkx_count *c = data;
	unsigned int i;

	if (mod)
		return 0;	/* module symbols: a module may reuse a name */
	for (i = 0; i < ARRAY_SIZE(qkx_syms); i++) {
		if (!(qkx_syms[i].groups & c->groups) || name[0] != qkx_syms[i].name[0] ||
		    strcmp(name, qkx_syms[i].name))
			continue;
		if (c->n[i]++ == 0)
			c->addr[i] = addr;
	}
	return 0;
}

/* ---- BTF --------------------------------------------------------------- */

/* The BTF format (include/uapi/linux/btf.h), defined here so the module does
 * not depend on how much of it this kernel's header carries. */
struct qkx_btf_header {
	u16 magic;
	u8 version;
	u8 flags;
	u32 hdr_len;
	u32 type_off;
	u32 type_len;
	u32 str_off;
	u32 str_len;
};

struct qkx_btf_type {
	u32 name_off;
	u32 info;
	u32 size_or_type;
};

enum {
	QKX_BTF_INT = 1, QKX_BTF_PTR, QKX_BTF_ARRAY, QKX_BTF_STRUCT, QKX_BTF_UNION,
	QKX_BTF_ENUM, QKX_BTF_FWD, QKX_BTF_TYPEDEF, QKX_BTF_VOLATILE, QKX_BTF_CONST,
	QKX_BTF_RESTRICT, QKX_BTF_FUNC, QKX_BTF_FUNC_PROTO, QKX_BTF_VAR, QKX_BTF_DATASEC,
	QKX_BTF_FLOAT, QKX_BTF_DECL_TAG, QKX_BTF_TYPE_TAG, QKX_BTF_ENUM64,
};

struct qkx_btf {
	u8 *data;
	const u8 *types;
	const char *strs;
	u32 types_len, strs_len;
	u32 *off;		/* type id -> byte offset in types; id 0 = void */
	u32 n;			/* ids 1..n-1 */
};

static inline u32 qkx_kind(const struct qkx_btf_type *t)
{
	return (t->info >> 24) & 0x1f;
}

static inline u32 qkx_vlen(const struct qkx_btf_type *t)
{
	return t->info & 0xffff;
}

static inline bool qkx_kflag(const struct qkx_btf_type *t)
{
	return t->info >> 31;
}

static const struct qkx_btf_type *qkx_type(const struct qkx_btf *b, u32 id)
{
	if (!id || id >= b->n)
		return NULL;
	return (const void *)(b->types + b->off[id]);
}

static const char *qkx_str(const struct qkx_btf *b, u32 off)
{
	return off < b->strs_len ? b->strs + off : "";
}

/* Bytes that follow struct btf_type for this kind, or -1 for a kind this
 * parser does not know (the BTF is then not used). */
static long qkx_extra(const struct qkx_btf_type *t)
{
	u32 v = qkx_vlen(t);

	switch (qkx_kind(t)) {
	case QKX_BTF_INT:
	case QKX_BTF_VAR:
	case QKX_BTF_DECL_TAG:
		return 4;
	case QKX_BTF_ARRAY:
		return 12;
	case QKX_BTF_STRUCT:
	case QKX_BTF_UNION:
	case QKX_BTF_DATASEC:
	case QKX_BTF_ENUM64:
		return 12L * v;
	case QKX_BTF_ENUM:
	case QKX_BTF_FUNC_PROTO:
		return 8L * v;
	case QKX_BTF_PTR:
	case QKX_BTF_FWD:
	case QKX_BTF_TYPEDEF:
	case QKX_BTF_VOLATILE:
	case QKX_BTF_CONST:
	case QKX_BTF_RESTRICT:
	case QKX_BTF_FUNC:
	case QKX_BTF_FLOAT:
	case QKX_BTF_TYPE_TAG:
		return 0;
	default:
		return -1;
	}
}

/* Index the type section. 0 = usable; any malformation = not usable. */
static int qkx_btf_index(struct qkx_btf *b, size_t size)
{
	const struct qkx_btf_header *h = (const void *)b->data;
	u32 pos, n = 1;
	int pass;

	if (size < sizeof(*h) || h->magic != 0xeB9F || h->version != 1 ||
	    h->hdr_len < sizeof(*h) || h->hdr_len > size ||
	    h->type_off > size - h->hdr_len || h->type_len > size - h->hdr_len - h->type_off ||
	    h->str_off > size - h->hdr_len || h->str_len > size - h->hdr_len - h->str_off ||
	    !h->str_len || b->data[h->hdr_len + h->str_off + h->str_len - 1] != '\0' ||
	    (h->type_off & 3))
		return -EINVAL;
	b->types = b->data + h->hdr_len + h->type_off;
	b->types_len = h->type_len;
	b->strs = (const char *)b->data + h->hdr_len + h->str_off;
	b->strs_len = h->str_len;
	for (pass = 0; pass < 2; pass++) {
		for (pos = 0, n = 1; pos < b->types_len; n++) {
			const struct qkx_btf_type *t = (const void *)(b->types + pos);
			long extra;

			if (b->types_len - pos < sizeof(*t))
				return -EINVAL;
			extra = qkx_extra(t);
			if (extra < 0 || extra > b->types_len - pos - sizeof(*t))
				return -EINVAL;
			if (pass)
				b->off[n] = pos;
			pos += sizeof(*t) + extra;
		}
		if (!pass) {
			if (n > 4000000)
				return -E2BIG;
			b->off = vzalloc(array_size(n, sizeof(u32)));
			if (!b->off)
				return -ENOMEM;
			b->n = n;
		}
	}
	return 0;
}

/* Read the running kernel's BTF. 0 = usable; anything else = no BTF. */
static int qkx_btf_load(struct qkx_btf *b)
{
	struct file *f;
	loff_t pos = 0;
	size_t size;
	int ret;

	f = filp_open(QKX_BTF_PATH, O_RDONLY, 0);
	if (IS_ERR(f))
		return PTR_ERR(f);
	size = i_size_read(file_inode(f));
	ret = -EINVAL;
	if (size < sizeof(struct qkx_btf_header) || size > QKX_BTF_MAX)
		goto out;
	ret = -ENOMEM;
	b->data = vzalloc(size);
	if (!b->data)
		goto out;
	ret = qkx_read(f, b->data, size, &pos);
	if (!ret)
		ret = qkx_btf_index(b, size);
out:
	filp_close(f, NULL);
	return ret;
}

static void qkx_btf_free(struct qkx_btf *b)
{
	vfree(b->off);
	vfree(b->data);
	memset(b, 0, sizeof(*b));
}

/* Size in bytes of a type, through typedefs and qualifiers. */
static int qkx_btf_size(const struct qkx_btf *b, u32 id, u64 *size, int depth)
{
	const struct qkx_btf_type *t = qkx_type(b, id);

	if (!t || depth > 16)
		return -EINVAL;
	switch (qkx_kind(t)) {
	case QKX_BTF_INT:
	case QKX_BTF_STRUCT:
	case QKX_BTF_UNION:
	case QKX_BTF_ENUM:
	case QKX_BTF_ENUM64:
	case QKX_BTF_FLOAT:
		*size = t->size_or_type;
		return 0;
	case QKX_BTF_PTR:
		*size = sizeof(void *);
		return 0;
	case QKX_BTF_TYPEDEF:
	case QKX_BTF_VOLATILE:
	case QKX_BTF_CONST:
	case QKX_BTF_RESTRICT:
	case QKX_BTF_TYPE_TAG:
		return qkx_btf_size(b, t->size_or_type, size, depth + 1);
	case QKX_BTF_ARRAY: {
		const u32 *a = (const u32 *)(t + 1);	/* type, index_type, nelems */
		u64 elem;
		int ret = qkx_btf_size(b, a[0], &elem, depth + 1);

		if (ret)
			return ret;
		*size = elem * a[2];
		return 0;
	}
	default:
		return -EINVAL;
	}
}

/* Bounded append; the caller sees a full buffer as an overlong signature. */
static void qkx_cat(char *buf, size_t len, const char *s)
{
	size_t n = strlen(buf);

	while (*s && n + 1 < len)
		buf[n++] = *s++;
	buf[n] = '\0';
}

/* gcc and clang spell some integer types differently in debug info. */
static const char *qkx_int_name(const char *n)
{
	static const char *const map[][2] = {
		{ "long unsigned int", "unsigned long" },
		{ "long int", "long" },
		{ "long long unsigned int", "unsigned long long" },
		{ "long long int", "long long" },
		{ "short unsigned int", "unsigned short" },
		{ "short int", "short" },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(map); i++)
		if (!strcmp(n, map[i][0]))
			return map[i][1];
	return n;
}

/* A type as text: qualifiers dropped, "struct x", typedef names kept, any
 * function type "fn". */
static int qkx_btf_name(const struct qkx_btf *b, u32 id, char *buf, size_t len, int depth)
{
	const struct qkx_btf_type *t;

	if (depth > 16)
		return -EINVAL;
	if (!id) {
		qkx_cat(buf, len, "void");
		return 0;
	}
	t = qkx_type(b, id);
	if (!t)
		return -EINVAL;
	switch (qkx_kind(t)) {
	case QKX_BTF_INT:
	case QKX_BTF_FLOAT:
		qkx_cat(buf, len, qkx_int_name(qkx_str(b, t->name_off)));
		return 0;
	case QKX_BTF_TYPEDEF:
		qkx_cat(buf, len, qkx_str(b, t->name_off));
		return 0;
	case QKX_BTF_STRUCT:
	case QKX_BTF_UNION:
	case QKX_BTF_ENUM:
	case QKX_BTF_ENUM64:
	case QKX_BTF_FWD:
		qkx_cat(buf, len, qkx_kind(t) == QKX_BTF_UNION ||
			(qkx_kind(t) == QKX_BTF_FWD && qkx_kflag(t)) ? "union " :
			qkx_kind(t) == QKX_BTF_ENUM || qkx_kind(t) == QKX_BTF_ENUM64 ? "enum " :
			"struct ");
		qkx_cat(buf, len, qkx_str(b, t->name_off));
		return 0;
	case QKX_BTF_PTR: {
		int ret = qkx_btf_name(b, t->size_or_type, buf, len, depth + 1);

		qkx_cat(buf, len, "*");
		return ret;
	}
	case QKX_BTF_ARRAY: {
		int ret = qkx_btf_name(b, *(const u32 *)(t + 1), buf, len, depth + 1);

		qkx_cat(buf, len, "[]");
		return ret;
	}
	case QKX_BTF_VOLATILE:
	case QKX_BTF_CONST:
	case QKX_BTF_RESTRICT:
	case QKX_BTF_TYPE_TAG:
		return qkx_btf_name(b, t->size_or_type, buf, len, depth + 1);
	case QKX_BTF_FUNC_PROTO:
		qkx_cat(buf, len, "fn");
		return 0;
	default:
		return -EINVAL;
	}
}

/* "ret(arg,arg)" for a FUNC_PROTO; a trailing "..." for varargs. */
static int qkx_btf_sig(const struct qkx_btf *b, u32 proto, char *buf, size_t len)
{
	const struct qkx_btf_type *t = qkx_type(b, proto);
	const u32 *p;
	u32 i;
	int ret;

	if (!t || qkx_kind(t) != QKX_BTF_FUNC_PROTO)
		return -EINVAL;
	buf[0] = '\0';
	ret = qkx_btf_name(b, t->size_or_type, buf, len, 0);
	qkx_cat(buf, len, "(");
	p = (const u32 *)(t + 1);	/* name_off, type pairs */
	for (i = 0; !ret && i < qkx_vlen(t); i++) {
		if (i)
			qkx_cat(buf, len, ",");
		if (!p[2 * i + 1] && i == qkx_vlen(t) - 1)
			qkx_cat(buf, len, "...");
		else
			ret = qkx_btf_name(b, p[2 * i + 1], buf, len, 0);
	}
	qkx_cat(buf, len, ")");
	if (!ret && strlen(buf) >= len - 1)
		ret = -E2BIG;
	return ret;
}

enum { QKX_OK, QKX_UNVERIFIED, QKX_MISMATCH };

/* Every BTF function of this name must have the expected prototype. */
static int qkx_check_func(const struct qkx_btf *b, const char *name, const char *sig)
{
	char *got;
	u32 id, found = 0;
	int verdict = QKX_UNVERIFIED;

	got = kmalloc(QKX_SIG_LEN, GFP_KERNEL);
	if (!got)
		return QKX_UNVERIFIED;
	for (id = 1; id < b->n; id++) {
		const struct qkx_btf_type *t = qkx_type(b, id);

		if (qkx_kind(t) != QKX_BTF_FUNC || strcmp(qkx_str(b, t->name_off), name))
			continue;
		found++;
		if (qkx_btf_sig(b, t->size_or_type, got, QKX_SIG_LEN)) {
			verdict = QKX_UNVERIFIED;
			break;
		}
		if (strcmp(got, sig)) {
			qkx_refuse("%s has the prototype '%s', expected '%s'", name, got, sig);
			verdict = QKX_MISMATCH;
			break;
		}
		verdict = QKX_OK;
	}
	kfree(got);
	return found ? verdict : QKX_UNVERIFIED;
}

/* Every BTF struct/union of this name that has the member must have it at the
 * compiled offset and size (not a bitfield). */
static int qkx_check_field(const struct qkx_btf *b, const struct qkx_layout *l)
{
	u32 id, i, found = 0;

	for (id = 1; id < b->n; id++) {
		const struct qkx_btf_type *t = qkx_type(b, id);
		const u32 *m;

		if ((qkx_kind(t) != QKX_BTF_STRUCT && qkx_kind(t) != QKX_BTF_UNION) ||
		    strcmp(qkx_str(b, t->name_off), l->type))
			continue;
		m = (const u32 *)(t + 1);	/* name_off, type, offset triples */
		for (i = 0; i < qkx_vlen(t); i++) {
			u32 bits = qkx_kflag(t) ? m[3 * i + 2] & 0xffffff : m[3 * i + 2];
			u32 bitsize = qkx_kflag(t) ? m[3 * i + 2] >> 24 : 0;
			u64 size;

			if (strcmp(qkx_str(b, m[3 * i]), l->member))
				continue;
			found++;
			if (qkx_btf_size(b, m[3 * i + 1], &size, 0))
				return QKX_UNVERIFIED;
			if (bitsize || bits != l->offset * 8 || (l->size && size != l->size)) {
				qkx_refuse("%s.%s is at bit %u, %llu bytes (bitfield %u), expected bit %u, %u bytes (0: any)",
					   l->type, l->member, bits, size, bitsize,
					   l->offset * 8, l->size);
				return QKX_MISMATCH;
			}
		}
	}
	return found ? QKX_OK : QKX_UNVERIFIED;
}

/* Every enumerator of this name must have the compiled value. */
static int qkx_check_enum(const struct qkx_btf *b, const struct qkx_layout *l)
{
	u32 id, i, found = 0;

	for (id = 1; id < b->n; id++) {
		const struct qkx_btf_type *t = qkx_type(b, id);
		const u32 *e = (const u32 *)(t + 1);

		if (qkx_kind(t) != QKX_BTF_ENUM && qkx_kind(t) != QKX_BTF_ENUM64)
			continue;
		for (i = 0; i < qkx_vlen(t); i++) {
			s64 v;

			if (qkx_kind(t) == QKX_BTF_ENUM) {
				if (strcmp(qkx_str(b, e[2 * i]), l->member))
					continue;
				v = (s32)e[2 * i + 1];
			} else {
				if (strcmp(qkx_str(b, e[3 * i]), l->member))
					continue;
				v = (s64)((u64)e[3 * i + 2] << 32 | e[3 * i + 1]);
			}
			found++;
			if (v != l->offset) {
				qkx_refuse("enum %s is %lld, expected %u", l->member, v, l->offset);
				return QKX_MISMATCH;
			}
		}
	}
	return found ? QKX_OK : QKX_UNVERIFIED;
}

/* ---- the check ---------------------------------------------------------- */

static bool qkx_release_known(const char *rel)
{
	unsigned int i, k;

	for (i = 0; i < ARRAY_SIZE(qkx_known_releases); i++) {
		size_t n = strlen(qkx_known_releases[i]);

		if (strncmp(rel, qkx_known_releases[i], n))
			continue;
		for (k = 0; k < 12; k++)
			if (!isxdigit(rel[n + k]) || isupper(rel[n + k]))
				break;
		if (k == 12 && (rel[n + 12] == ' ' || rel[n + 12] == '\0'))
			return true;
	}
	return false;
}

static bool qkx_in(unsigned long a, unsigned long lo, unsigned long hi)
{
	return lo && hi && a >= lo && a < hi;
}

int qkx_selfcheck(u32 groups, const struct qkx_layout *const *tables, const size_t *counts,
		  unsigned int n_tables)
{
	int (*each)(int (*)(void *, const char *, struct module *, unsigned long), void *);
	int (*size_off)(unsigned long, unsigned long *, unsigned long *);
	unsigned long stext, etext, end, symsize, symoff;
	struct qkx_btf btf = { };
	struct qkx_count *count;
	const char *banner;
	char rel[65];
	unsigned int i, t, mismatch = 0, unverified = 0, verified = 0;
	bool known, have_btf;
	int ret;

	groups |= QKX_G_ALL;
	/* Identity: /proc/version's text, for the log and the release list. */
	banner = (const char *)qkx_lookup("linux_banner");
	if (!banner || strncmp(banner, "Linux version ", 14)) {
		qkx_refuse("linux_banner %s, expected 'Linux version ...'",
			   banner ? "has another text" : "is not in kallsyms");
		return -ENOENT;
	}
	for (i = 0; i < QKX_BANNER_MAX && banner[i] && banner[i] != '\n'; i++)
		;
	pr_info("quest_kexec: selfcheck: %.*s\n", (int)i, banner);
	for (i = 0; i < sizeof(rel) - 1 && banner[14 + i] && banner[14 + i] != ' '; i++)
		rel[i] = banner[14 + i];
	rel[i] = '\0';
	known = qkx_release_known(rel);

	/* 1. Names. */
	each = (void *)qkx_lookup("kallsyms_on_each_symbol");
	size_off = (void *)qkx_lookup("kallsyms_lookup_size_offset");
	stext = qkx_lookup("_stext");
	etext = qkx_lookup("_etext");
	end = qkx_lookup("_end");
	if (!each || !size_off || !qkx_in(etext, stext, end)) {
		qkx_refuse("kallsyms: on_each_symbol %d, lookup_size_offset %d, _stext < _etext < _end %d, expected 1 for each",
			   !!each, !!size_off, qkx_in(etext, stext, end));
		return -ENOENT;
	}
	count = kzalloc(sizeof(*count), GFP_KERNEL);
	if (!count)
		return -ENOMEM;
	count->groups = groups;
	mutex_lock(&module_mutex);
	each(qkx_count_cb, count);
	mutex_unlock(&module_mutex);
	for (i = 0; i < ARRAY_SIZE(qkx_syms); i++) {
		const struct qkx_sym *s = &qkx_syms[i];
		unsigned long a = count->addr[i];
		bool ok;

		symsize = symoff = 0;
		if (!(s->groups & groups) || (!count->n[i] && s->optional))
			continue;
		ok = count->n[i] == 1 && qkx_lookup(s->name) == a &&
			size_off(a, &symsize, &symoff) && !symoff;
		if (ok && s->kind == QKX_TEXT)
			ok = qkx_in(a, stext, etext) && symsize;
		else if (ok)
			ok = qkx_in(a, etext, end) && symsize >= s->min_size;
		if (!ok) {
			qkx_refuse("symbol %s: %u in the kernel, %s, %lu bytes, offset %lu; expected 1 in %s, at least %u bytes, offset 0",
				   s->name, count->n[i],
				   qkx_in(a, stext, etext) ? "text" : qkx_in(a, etext, end) ? "data" : "elsewhere",
				   symsize, symoff, s->kind == QKX_TEXT ? "text" : "data",
				   s->kind == QKX_TEXT ? 1 : s->min_size);
			mismatch++;
		}
	}
	kfree(count);
	if (mismatch)
		return -EPROTO;

	/* 2. BTF: layouts, enum values and prototypes. */
	ret = qkx_btf_load(&btf);
	have_btf = !ret;
	if (!have_btf)
		pr_info("quest_kexec: selfcheck: no usable BTF (%d)\n", ret);
	for (i = 0; i < ARRAY_SIZE(qkx_syms); i++) {
		const struct qkx_sym *s = &qkx_syms[i];
		int v;

		if (!(s->groups & groups) || s->kind != QKX_TEXT)
			continue;
		v = have_btf ? qkx_check_func(&btf, s->name, s->sig) : QKX_UNVERIFIED;
		if (v == QKX_UNVERIFIED && have_btf)
			pr_info("quest_kexec: selfcheck: %s() not in BTF\n", s->name);
		mismatch += v == QKX_MISMATCH;
		unverified += v == QKX_UNVERIFIED;
		verified += v == QKX_OK;
	}
	for (t = 0; t < n_tables; t++) {
		for (i = 0; i < counts[t]; i++) {
			const struct qkx_layout *l = &tables[t][i];
			int v;

			if (!(l->groups & groups))
				continue;
			if (!have_btf)
				v = QKX_UNVERIFIED;
			else if (l->is_enum)
				v = qkx_check_enum(&btf, l);
			else
				v = qkx_check_field(&btf, l);
			if (v == QKX_UNVERIFIED && have_btf)
				pr_info("quest_kexec: selfcheck: %s%s%s not in BTF\n", l->is_enum ? "" : l->type,
					l->is_enum ? "" : ".", l->member);
			mismatch += v == QKX_MISMATCH;
			unverified += v == QKX_UNVERIFIED;
			verified += v == QKX_OK;
		}
	}
	qkx_btf_free(&btf);

	/* 3. Verdict. */
	pr_emerg("quest_kexec: selfcheck: release %s %s; BTF %s; verified %u, unverified %u, mismatched %u\n",
		 rel, known ? "listed" : "not listed", have_btf ? "read" : "absent",
		 verified, unverified, mismatch);
	if (mismatch)
		return -EPROTO;
	if (unverified && !known) {
		qkx_refuse("%u of %u names and layouts cannot be verified (BTF %s) and release %s is not one this module was checked against; expected 0",
			   unverified, verified + unverified, have_btf ? "read" : "absent", rel);
		return -ENODEV;
	}
	return 0;
}
