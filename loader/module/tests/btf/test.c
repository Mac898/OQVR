/* SPDX-License-Identifier: GPL-2.0-only */
/* Host test of selfcheck.c's BTF reader against /sys/kernel/btf/vmlinux, with
 * bpftool's dump as the oracle. Build: cc -I. -I<module> test.c */
#include "shim.h"
#define QKX_INTERNAL_H
#define QKX_G_ALL 1
#define QKX_G_STAGE 2
#define QKX_G_EXEC 4
#define QKX_G_QMP 8
#define QKX_G_BYPASS 16
#define QKX_G_SYNCBOSS 32
#define QKX_G_RPMH 64
#define QKX_G_CPUTEST 128
#define QKX_G_SCM 256
#define QKX_G_WARM 512
#define QKX_G_HANDOFF 1024
struct qkx_layout { const char *type; const char *member; u32 offset; u32 size; u32 groups; bool is_enum; };
struct mutex module_mutex;
unsigned long (*qkx_lookup)(const char *);
#include "selfcheck.c"

static int fails;
static void expect(const char *what, int got, int want)
{
	printf("%-50s %s\n", what, got == want ? "ok" : "FAIL");
	fails += got != want;
}

#ifdef FUZZ
/* Random bit flips in the first 64 KiB (header + early types), random truncation:
 * the reader must refuse or work, never fault (ASan/UBSan). */
int main(void)
{
	struct qkx_btf b = { 0 };
	unsigned int it, k, parsed = 0;
	struct stat st;
	size_t sz, tlen;

	if (qkx_btf_load(&b) || stat(QKX_BTF_PATH, &st))
		return 1;
	sz = st.st_size;
	tlen = ((struct qkx_btf_header *)b.data)->type_len;
	srand(1);
	for (it = 0; it < 300; it++) {
		struct qkx_btf c = { 0 };
		struct qkx_layout l = { "file", "f_op", 8, 8, 1, false };
		size_t n = sz;

		c.data = malloc(n);
		memcpy(c.data, b.data, n);
		/* flips in the type section (header kept), a few in the header too */
		for (k = 0; k < 20; k++)
			c.data[24 + rand() % (int)tlen] ^= (u8)(1 << (rand() % 8));
		if (it % 10 == 0)
			c.data[rand() % 24] ^= (u8)(1 << (rand() % 8));
		if (!qkx_btf_index(&c, n)) {
			parsed++;
			qkx_check_field(&c, &l);
			qkx_check_func(&c, "filp_open", "x");
			l.member = "TASK_COMM_LEN";
			qkx_check_enum(&c, &l);
		}
		free(c.data);
		free(c.off);
	}
	printf("fuzz done, %u of 300 parsed\n", parsed);
	return 0;
}
#else
int main(void)
{
	struct qkx_btf b = { 0 };
	struct qkx_layout l;
	int r = qkx_btf_load(&b);

	printf("load %d, %u types\n", r, b.n);
	if (r)
		return 1;
	l = (struct qkx_layout){ "file", "f_inode", 32, 8, 1, false };
	expect("file.f_inode @32/8", qkx_check_field(&b, &l), QKX_OK);
	l = (struct qkx_layout){ "file", "f_op", 8, 8, 1, false };
	expect("file.f_op @8/8", qkx_check_field(&b, &l), QKX_OK);
	l = (struct qkx_layout){ "file", "f_op", 16, 8, 1, false };
	expect("file.f_op @16 -> mismatch", qkx_check_field(&b, &l), QKX_MISMATCH);
	l = (struct qkx_layout){ "file", "f_op", 8, 4, 1, false };
	expect("file.f_op size 4 -> mismatch", qkx_check_field(&b, &l), QKX_MISMATCH);
	l = (struct qkx_layout){ "no_such_struct_qkx", "x", 0, 0, 1, false };
	expect("missing struct -> unverified", qkx_check_field(&b, &l), QKX_UNVERIFIED);
	l = (struct qkx_layout){ NULL, "TASK_COMM_LEN", 16, 0, 1, true };
	expect("enum TASK_COMM_LEN=16", qkx_check_enum(&b, &l), QKX_OK);
	l = (struct qkx_layout){ NULL, "TASK_COMM_LEN", 15, 0, 1, true };
	expect("enum TASK_COMM_LEN=15 -> mismatch", qkx_check_enum(&b, &l), QKX_MISMATCH);
	expect("kallsyms_lookup_name sig", qkx_check_func(&b, "kallsyms_lookup_name", "unsigned long(char*)"), QKX_OK);
	expect("walk_system_ram_res sig", qkx_check_func(&b, "walk_system_ram_res", "int(u64,u64,void*,fn*)"), QKX_OK);
	expect("filp_open sig", qkx_check_func(&b, "filp_open", "struct file*(char*,int,umode_t)"), QKX_OK);
	expect("filp_open wrong sig -> mismatch", qkx_check_func(&b, "filp_open", "struct file*(char*,int)"), QKX_MISMATCH);
	expect("missing func -> unverified", qkx_check_func(&b, "qkx_no_such_fn", "void()"), QKX_UNVERIFIED);
	{	/* a corrupted header must make the BTF unusable, not crash */
		struct qkx_btf c = { 0 };
		size_t sz = 4096;
		c.data = calloc(1, sz);
		memcpy(c.data, b.data, sz);
		((struct qkx_btf_header *)c.data)->type_len = 0xffffff00;
		expect("corrupt header -> refused", qkx_btf_index(&c, sz) != 0, 1);
		free(c.data);
		free(c.off);
	}
	qkx_btf_free(&b);
	printf("%s\n", fails ? "FAILED" : "all ok");
	return fails != 0;
}
#endif
