/* SPDX-License-Identifier: GPL-2.0-only */
/* Runs the self-check itself (selfcheck.c) on the host for one built module
 * against one kernel: check TABLES BTF MAP RELEASE.
 *   TABLES   tables.py's output for the module (loader or ion_secmap)
 *   BTF      that kernel's BTF (pahole --btf_encode_detached, or a copy of
 *            /sys/kernel/btf/vmlinux); "-" for a kernel without one
 *   MAP      its symbols as `llvm-nm -n -S` or System.map lines
 *   RELEASE  its `uname -r`
 * Exit 0 when the self-check accepts the kernel; its own lines say why not. */
#include <sys/mman.h>
#include "shim.h"
#include "../../selfcheck.c"

struct mutex module_mutex;
unsigned long (*qkx_lookup)(const char *);

static struct { char name[128]; unsigned long addr, size; } *map;
static unsigned int n_map;
static struct qkx_layout layout[256];
static size_t n_layout;

/* The map is moved to a mapping of this process, so that the self-check can
 * call the two kallsyms walkers and read linux_banner at their own addresses. */
static unsigned long fake_lookup(const char *name)
{
	unsigned int i;

	for (i = 0; i < n_map; i++)
		if (!strcmp(map[i].name, name))
			return map[i].addr;
	return 0;
}

static int fake_each(int (*fn)(void *, const char *, struct module *, unsigned long), void *data)
{
	unsigned int i;

	for (i = 0; i < n_map; i++)
		fn(data, map[i].name, NULL, map[i].addr);
	return 0;
}

static int fake_size(unsigned long a, unsigned long *size, unsigned long *off)
{
	unsigned int i;

	for (i = 0; i < n_map; i++)
		if (map[i].addr == a) {
			*size = map[i].size;
			*off = 0;
			return 1;
		}
	return 0;
}

/* A jump to fn at the address of kernel function name. */
static void hook(const char *name, void *fn)
{
	unsigned char *p = (unsigned char *)fake_lookup(name);

	if (!p)
		return;
#if defined(__x86_64__)
	memcpy(p, "\x48\xb8", 2);		/* movabs $fn, %rax */
	memcpy(p + 2, &fn, 8);
	memcpy(p + 10, "\xff\xe0", 2);		/* jmp *%rax */
#elif defined(__aarch64__)
	memcpy(p, "\x50\x00\x00\x58\x00\x02\x1f\xd6", 8);	/* ldr x16, .+8; br x16 */
	memcpy(p + 8, &fn, 8);
	__builtin___clear_cache((char *)p, (char *)p + 16);
#else
#error "host architecture not supported"
#endif
}

static void move_map(const char *release)
{
	unsigned long lo = fake_lookup("_stext") & ~0xfffUL, len = fake_lookup("_end") - lo;
	unsigned long at;
	unsigned int i;
	void *m = mmap(NULL, len + 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
		       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);

	if (!lo || m == MAP_FAILED)
		exit(2);
	at = (unsigned long)m;
	for (i = 0; i < n_map; i++)
		map[i].addr = map[i].addr >= lo && map[i].addr <= lo + len ?
			map[i].addr - lo + at : 0;
	hook("kallsyms_on_each_symbol", fake_each);
	hook("kallsyms_lookup_size_offset", fake_size);
	if (fake_lookup("linux_banner"))
		sprintf((char *)fake_lookup("linux_banner"), "Linux version %s x\n", release);
}

static char *dup(const char *s)
{
	return strcmp(s, "-") ? strdup(s) : NULL;
}

int main(int argc, char **argv)
{
	const struct qkx_layout *tables[1] = { layout };
	size_t counts[1];
	char line[512], a[128], b[128];
	unsigned int groups = 0, i, k, missing = 0;
	unsigned long v[4];
	static u32 want[ARRAY_SIZE(qkx_syms)];
	FILE *f;
	int ret;

	if (argc != 5 || !(f = fopen(argv[1], "r")))
		return 2;
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "layout %127s %127s %lu %lu %lu %lu", a, b, v, v + 1, v + 2, v + 3) == 6) {
			layout[n_layout++] = (struct qkx_layout){ dup(a), strdup(b), v[0], v[1], v[2], v[3] };
			groups |= v[2];
		} else if (sscanf(line, "sym %127s %lu %lu %lu %lu", a, v, v + 1, v + 2, v + 3) == 5) {
			for (i = 0; i < ARRAY_SIZE(qkx_syms); i++)
				if (!strcmp(qkx_syms[i].name, a))
					want[i] = v[3];
		}
	}
	fclose(f);
	setenv("QKX_BTF", argv[2], 1);
	map = calloc(400000, sizeof(*map));
	f = fopen(argv[3], "r");
	if (!map || !f)
		return 2;
	while (fgets(line, sizeof(line), f) && n_map < 400000) {
		char t;

		/* first without a size: a type letter such as D is a hex digit too */
		if (sscanf(line, "%lx %c %127s %c", v, &t, a, b) == 3 && line[17] == t && line[18] == ' ')
			map[n_map].size = 0;
		else if (sscanf(line, "%lx %lx %c %127s", v, v + 1, &t, a) == 4)
			map[n_map].size = v[1];
		else
			continue;
		map[n_map].addr = v[0];
		strcpy(map[n_map++].name, a);
	}
	fclose(f);
	/* System.map has no sizes: up to the next symbol, as kallsyms does */
	for (i = 0; i + 1 < n_map; i++)
		for (k = i + 1; !map[i].size && k < n_map; k++)
			map[i].size = map[k].addr - map[i].addr;
	move_map(argv[4]);
	qkx_lookup = fake_lookup;
	counts[0] = n_layout;
	/* the loader's checks as the app's launch selects them (launch.sh) */
	if (!(groups & QKX_G_SECMAP))
		groups = QKX_G_ALL | QKX_G_STAGE | QKX_G_EXEC | QKX_G_BYPASS | QKX_G_SYNCBOSS |
			 QKX_G_RPMH | QKX_G_SCM | QKX_G_HANDOFF;
	for (i = 0; i < ARRAY_SIZE(qkx_syms); i++) {
		if (!(qkx_syms[i].groups & (groups | QKX_G_ALL)) || qkx_syms[i].kind != QKX_DATA)
			continue;
		for (k = 0; k < n_map; k++)
			if (!strcmp(map[k].name, qkx_syms[i].name) && map[k].size < want[i]) {
				printf("%s: %lu bytes, the module reads %u\n", map[k].name,
				       map[k].size, want[i]);
				missing++;
			}
	}
	ret = qkx_selfcheck(groups, tables, counts, 1);
	printf("selfcheck groups %#x: %d%s\n", groups, ret, missing ? ", data too small" : "");
	return ret || missing;
}
