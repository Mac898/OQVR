// SPDX-License-Identifier: GPL-3.0-or-later
// This start's changes to Linux's device tree, the same the app makes (apk/src/.../Fdt.java) and by the same rules:
//   - the memory the secure side holds, as /reserved-memory/qkx-ionsec (no-map), in blocks of 2 MiB, at most 40 of them
//   - the display panel's compatible, the battery pack's age, the end of the initramfs
//   - for one storage chip, the power cycle at its start
// and what only the starter adds: words at the end of the command line.
#include "starter.h"
#include <stdlib.h>
#include <string.h>

#define BLOCK (2ull << 20)
#define MAX_BLOCKS 40                           // the next kernel's early memblock array has 128 places
#define WINDOW_LO 0x90000000ull                 // the loader's window
#define WINDOW_HI 0x93400000ull
#define TREE_MAX ((2 << 20) - 4096)
enum { BEGIN = 1, END_NODE, PROP, NOP, END = 9 };

struct tree {
	uint8_t *st, *str;                      // the structure and strings blocks, each with room for TREE_MAX
	size_t nst, nstr, nrsv;
	const uint8_t *rsv;
	uint32_t last_comp, cpu;
};

static uint32_t get(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint64_t get8(const uint8_t *p) { return (uint64_t)get(p) << 32 | get(p + 4); }
static void set(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void set8(uint8_t *p, uint64_t v) { set(p, v >> 32); set(p + 4, v); }
static size_t up4(size_t n) { return (n + 3) & ~(size_t)3; }

// The offset after the token at AT, or 0 when it does not fit.
static size_t after(const struct tree *t, size_t at)
{
	size_t n;

	if (at + 4 > t->nst)
		return 0;
	switch (get(t->st + at)) {
	case BEGIN:
		n = strnlen((char *)t->st + at + 4, t->nst - at - 4);
		at += 4 + up4(n + 1);
		break;
	case PROP:
		if (at + 12 > t->nst || get(t->st + at + 4) > t->nst || get(t->st + at + 8) >= t->nstr)
			return 0;
		at += 12 + up4(get(t->st + at + 4));
		break;
	case END_NODE: case NOP: case END:
		at += 4;
		break;
	default:
		return 0;
	}
	return at <= t->nst ? at : 0;
}

static const char *open_tree(const struct buf *in, struct tree *t)
{
	const uint8_t *b = in->p;
	size_t at, o_st, o_str, o_rsv;
	int depth = 0;

	memset(t, 0, sizeof *t);
	if (in->n < 40 || in->n > TREE_MAX || get(b) != 0xd00dfeed || get(b + 4) != in->n || get(b + 20) < 17)
		return "not a device tree";
	o_st = get(b + 8), o_str = get(b + 12), o_rsv = get(b + 16);
	t->last_comp = get(b + 24), t->cpu = get(b + 28), t->nstr = get(b + 32), t->nst = get(b + 36);
	if (o_rsv < 40 || o_rsv > in->n || o_st > in->n || t->nst > in->n - o_st || o_str > in->n ||
	    t->nstr > in->n - o_str || !t->nstr || b[o_str + t->nstr - 1])
		return "the device tree is damaged";
	t->rsv = b + o_rsv;
	do {
		if (o_rsv + t->nrsv + 16 > in->n)
			return "the device tree is damaged";
		t->nrsv += 16;
	} while (get8(t->rsv + t->nrsv - 16) || get8(t->rsv + t->nrsv - 8));
	t->st = malloc(TREE_MAX), t->str = malloc(TREE_MAX);
	if (!t->st || !t->str)
		return "no memory";
	memcpy(t->st, b + o_st, t->nst), memcpy(t->str, b + o_str, t->nstr);
	for (at = 0; at + 4 <= t->nst; ) {
		uint32_t k = get(t->st + at);

		if (!(at = after(t, at)))
			break;
		depth += k == BEGIN ? 1 : k == END_NODE ? -1 : 0;
		if (k == END)
			return depth || at != t->nst ? "the device tree is damaged" : NULL;
		if (depth < 0 || (!depth && k != END_NODE))
			break;
	}
	return "the device tree is damaged";
}

static bool splice(struct tree *t, size_t at, size_t del, size_t add)
{
	if (t->nst - del + add > TREE_MAX)
		return false;
	memmove(t->st + at + add, t->st + at + del, t->nst - at - del);
	memset(t->st + at, 0, add);
	t->nst += add - del;
	return true;
}

// Nodes are held by the offset of their first property or child.
static size_t inside(const struct tree *t, size_t node) { return after(t, node); }

// Calls F for each node; stops at the first true.
static size_t find(const struct tree *t, bool (*f)(const struct tree *, size_t in, const char *path, const void *), const void *a)
{
	char path[1024] = "";
	size_t len[32], at = 0;
	int d = 0;

	for (; at < t->nst; at = after(t, at)) {
		uint32_t k = get(t->st + at);

		if (k == BEGIN) {
			size_t n = strlen(path);

			if (d == 32 || n + 2 + strlen((char *)t->st + at + 4) > sizeof path)
				return 0;
			len[d++] = n;
			if (d > 1)
				sprintf(path + n, "/%s", (char *)t->st + at + 4);
			if (f(t, inside(t, at), path, a))
				return inside(t, at);
		} else if (k == END_NODE) {
			path[len[--d]] = 0;
		} else if (k == END) {
			break;
		}
	}
	return 0;
}

static bool is_path(const struct tree *t, size_t in, const char *path, const void *want)
{
	(void)t, (void)in;
	return !strcmp(path, want);
}
static size_t node(const struct tree *t, const char *path) { return find(t, is_path, path); }

// The offset of the property's token in the node, or 0.
static size_t prop(const struct tree *t, size_t in, const char *name)
{
	for (size_t at = in; at; at = after(t, at)) {
		uint32_t k = get(t->st + at);

		if (k == PROP && !strcmp((char *)t->str + get(t->st + at + 8), name))
			return at;
		if (k != PROP && k != NOP)
			break;
	}
	return 0;
}

static const uint8_t *value(const struct tree *t, size_t in, const char *name, size_t *n)
{
	size_t p = in ? prop(t, in, name) : 0;

	*n = p ? get(t->st + p + 4) : 0;
	return p ? t->st + p + 12 : NULL;
}

static long name_at(struct tree *t, const char *name)
{
	size_t n = strlen(name) + 1;

	for (size_t i = 0; i + n <= t->nstr; i++)
		if (!memcmp(t->str + i, name, n))
			return i;
	if (t->nstr + n > TREE_MAX)
		return -1;
	memcpy(t->str + t->nstr, name, n);
	t->nstr += n;
	return t->nstr - n;
}

// Sets a property; a new one goes first in its node.
static bool put_prop(struct tree *t, size_t in, const char *name, const void *v, size_t n)
{
	size_t p = prop(t, in, name), old = p ? up4(get(t->st + p + 4)) + 12 : 0;
	long s = name_at(t, name);

	if (!p)
		p = in;
	if (s < 0 || !splice(t, p, old, 12 + up4(n)))
		return false;
	set(t->st + p, PROP), set(t->st + p + 4, n), set(t->st + p + 8, s);
	memcpy(t->st + p + 12, v, n);
	return true;
}

static void drop_prop(struct tree *t, size_t in, const char *name)
{
	size_t p = prop(t, in, name);

	if (p)
		splice(t, p, 12 + up4(get(t->st + p + 4)), 0);
}

struct want { const char *text; bool prefix; int n; };
static bool compat_is(const struct tree *t, size_t in, const char *path, const void *arg)
{
	struct want *w = (struct want *)arg;
	size_t n;
	const char *v = (const char *)value(t, in, "compatible", &n);

	(void)path;
	for (const char *s = v; v && s < v + n; s += strnlen(s, v + n - s) + 1)
		if (w->prefix ? !strncmp(s, w->text, strlen(w->text)) && strstr(s, "panel") : !strcmp(s, w->text)) {
			w->n++;
			break;
		}
	return false;
}
static bool compat_first(const struct tree *t, size_t in, const char *path, const void *arg)
{
	struct want w = *(const struct want *)arg;

	w.n = 0;
	compat_is(t, in, path, &w);
	return w.n;
}
// The one node with that compatible; 0 when there is none or more than one.
static size_t the_one(const struct tree *t, const char *text, bool prefix)
{
	struct want w = { text, prefix, 0 };

	find(t, compat_is, &w);
	return w.n == 1 ? find(t, compat_first, &w) : 0;
}

struct handle { uint8_t v[4]; };
static bool has_handle(const struct tree *t, size_t in, const char *path, const void *arg)
{
	size_t n;
	const uint8_t *v = value(t, in, "phandle", &n);

	(void)path;
	return v && n == 4 && !memcmp(v, arg, 4);
}

// --- memory
struct list { struct range v[256]; int n; bool full; };
static void add(struct list *l, uint64_t lo, uint64_t hi)
{
	if (l->n == 256)
		l->full = true;
	else if (hi > lo)
		l->v[l->n++] = (struct range){ lo, hi };
}
static bool hit(const struct list *l, uint64_t lo, uint64_t hi)
{
	for (int i = 0; i < l->n; i++)
		if (lo < l->v[i].hi && l->v[i].lo < hi)
			return true;
	return false;
}
// The part from LO on that the ranges cover without a gap ends here.
static uint64_t covered(const struct list *l, uint64_t lo)
{
	for (bool moved = true; moved; ) {
		moved = false;
		for (int i = 0; i < l->n; i++)
			if (l->v[i].lo <= lo && l->v[i].hi > lo)
				lo = l->v[i].hi, moved = true;
	}
	return lo;
}
static void add_reg(const struct tree *t, size_t in, struct list *l)
{
	size_t n;
	const uint8_t *v = value(t, in, "reg", &n);

	for (size_t i = 0; v && i + 16 <= n; i += 16)
		add(l, get8(v + i), get8(v + i) + get8(v + i + 8));
}

struct areas { struct list memory, nomap, busy; };
static bool collect(const struct tree *t, size_t in, const char *path, const void *arg)
{
	struct areas *a = (struct areas *)arg;
	const char *slash = strrchr(path, '/');
	size_t n;
	const char *s;

	if (slash == path && (!strcmp(path, "/memory") || !strncmp(path, "/memory@", 8)))
		add_reg(t, in, &a->memory);
	if (strncmp(path, "/reserved-memory/", 17) || slash != path + 16)
		return false;
	s = (const char *)value(t, in, "status", &n);
	if (s && strcmp(s, "okay") && strcmp(s, "ok"))
		return false;
	add_reg(t, in, value(t, in, "no-map", &n) ? &a->nomap : &a->busy);
	return false;
}

static int by_lo(const void *a, const void *b)
{
	const struct range *x = a, *y = b;

	return x->lo < y->lo ? -1 : x->lo > y->lo;
}

static const char *reserve(struct tree *t, const struct ranges *in, uint64_t initrd, uint64_t initrd_end)
{
	static struct areas a;
	size_t rm = node(t, "/reserved-memory"), n, at;
	struct range *m;
	int k = 0;
	long s_nomap, s_reg;

	if (!in->n)
		return NULL;
	if (node(t, "/reserved-memory/qkx-ionsec"))
		return "the device tree has a secure list already";
	memset(&a, 0, sizeof a);
	find(t, collect, &a);
	if (!rm || !a.memory.n || a.memory.full || a.nomap.full || a.busy.full)
		return "the device tree's memory cannot be read";
	add(&a.busy, WINDOW_LO, WINDOW_HI);
	add(&a.busy, initrd, initrd_end);
	for (size_t i = 0; i + 16 < t->nrsv; i += 16)
		add(&a.busy, get8(t->rsv + i), get8(t->rsv + i) + get8(t->rsv + i + 8));
	m = calloc(in->n, sizeof *m);
	if (!m)
		return "no memory";
	memcpy(m, in->v, in->n * sizeof *m);
	qsort(m, in->n, sizeof *m, by_lo);
	for (int i = 0; i < in->n; i++) {
		uint64_t lo = m[i].lo & ~(BLOCK - 1), hi = (m[i].hi + BLOCK - 1) & ~(BLOCK - 1);

		if (k && lo <= m[k - 1].hi)
			m[k - 1].hi = hi > m[k - 1].hi ? hi : m[k - 1].hi;
		else
			m[k++] = (struct range){ lo, hi };
	}
	// too many: the two neighbours with the smallest gap become one, where the gap is memory nobody reserved
	while (k > MAX_BLOCKS) {
		int best = -1;

		for (int i = 0; i + 1 < k; i++) {
			uint64_t lo = m[i].hi, hi = m[i + 1].lo;

			if (covered(&a.memory, lo) >= hi && !hit(&a.busy, lo, hi) && !hit(&a.nomap, lo, hi) &&
			    (best < 0 || hi - lo < m[best + 1].lo - m[best].hi))
				best = i;
		}
		if (best < 0) {
			free(m);
			return "secure memory lies in too many places";
		}
		m[best].hi = m[best + 1].hi;
		memmove(m + best + 1, m + best + 2, (k - best - 2) * sizeof *m);
		k--;
	}
	for (int i = 0; i < k; i++)
		if (hit(&a.busy, m[i].lo, m[i].hi)) {
			say("secure memory %#llx-%#llx is where Linux goes", (unsigned long long)m[i].lo,
			    (unsigned long long)m[i].hi);
			free(m);
			return "secure memory lies where Linux needs it";
		}
	// the node goes first among the children: no-map, then reg
	for (at = rm; get(t->st + at) == PROP || get(t->st + at) == NOP; )
		at = after(t, at);
	s_nomap = name_at(t, "no-map"), s_reg = name_at(t, "reg");
	n = 16 + 16 + 12 + 16 * (size_t)k + 4;
	if (s_nomap < 0 || s_reg < 0 || !splice(t, at, 0, n)) {
		free(m);
		return "the device tree has no room";
	}
	set(t->st + at, BEGIN), memcpy(t->st + at + 4, "qkx-ionsec", 11);
	at += 16;
	set(t->st + at, PROP), set(t->st + at + 4, 1), set(t->st + at + 8, s_nomap);    // one zero byte, as the app
	at += 16;
	set(t->st + at, PROP), set(t->st + at + 4, 16 * k), set(t->st + at + 8, s_reg);
	at += 12;
	for (int i = 0; i < k; i++, at += 16)
		set8(t->st + at, m[i].lo), set8(t->st + at + 8, m[i].hi - m[i].lo);
	set(t->st + at, END_NODE);
	free(m);
	return NULL;
}

const char *tree_keeps(const struct buf *in, const struct ranges *r)
{
	static struct areas a;
	struct tree t;
	const char *why = open_tree(in, &t);

	memset(&a, 0, sizeof a);
	if (!why)
		find(&t, collect, &a);
	for (int i = 0; !why && i < r->n; i++)
		if (r->v[i].hi <= r->v[i].lo || covered(&a.nomap, r->v[i].lo) < r->v[i].hi) {
			say("%#llx-%#llx is not kept from Linux", (unsigned long long)r->v[i].lo,
			    (unsigned long long)r->v[i].hi);
			why = "memory in use by another processor is not kept from Linux";
		}
	free(t.st), free(t.str);
	return why;
}

static const char *power_cycle(struct tree *t)
{
	static const char *const supply[] = { "vcc-supply", "vccq-supply" };
	size_t n, ufs = the_one(t, "qcom,sm8250-ufshc", false);
	uint8_t h[2][4];

	for (int i = 0; i < 2; i++) {
		const uint8_t *v = value(t, ufs, supply[i], &n);

		if (!v || n != 4)
			return "the storage chip needs a power cycle the device tree cannot give";
		memcpy(h[i], v, 4);
	}
	if (!put_prop(t, ufs, "oculus,power-cycle-at-probe", "", 0))
		return "the device tree has no room";
	for (int i = 0; i < 2; i++) {
		size_t s = find(t, has_handle, h[i]);

		if (!s || !prop(t, s, "regulator-always-on"))
			return "the storage chip needs a power cycle the device tree cannot give";
		drop_prop(t, s, "regulator-always-on");
	}
	return NULL;
}

const char *tree_build(const struct buf *in, const struct tree_in *w, struct buf *out)
{
	struct tree t;
	uint8_t cell[8], *p;
	const uint8_t *v;
	size_t ch, n, at;
	uint64_t initrd = 0;
	char args[4096];
	const char *why = open_tree(in, &t);

	*out = (struct buf){ 0 };
	if (why)
		goto done;
	ch = node(&t, "/chosen");
	v = value(&t, ch, "linux,initrd-start", &n);
	if (v && n == 8)
		initrd = get8(v);
	v = value(&t, ch, "bootargs", &n);
	why = "the device tree is not prepared for the loader";
	if (!v || !n || !initrd || !value(&t, ch, "linux,initrd-end", &at) || at != 8)
		goto done;
	why = "the command line is too long";
	if (snprintf(args, sizeof args, "%s%s%s", (const char *)v, w->bootargs ? " " : "",
		     w->bootargs ? w->bootargs : "") >= 2048)       // the kernel's own limit
		goto done;
	why = "the device tree has no room";
	set8(cell, initrd + w->initrd_len);
	if (!put_prop(&t, ch, "linux,initrd-end", cell, 8) ||
	    !put_prop(&t, node(&t, "/chosen"), "bootargs", args, strlen(args) + 1))
		goto done;
	why = reserve(&t, &w->secure, initrd, initrd + w->initrd_len);
	if (why)
		goto done;
	at = the_one(&t, "oculus,hollywood-", true);
	value(&t, at, "compatible", &n);
	why = "the device tree has no single display panel";
	if (!at || !w->panel || strnlen((char *)value(&t, at, "compatible", &n), n) + 1 != n ||
	    !put_prop(&t, at, "compatible", w->panel, strlen(w->panel) + 1))
		goto done;
	at = the_one(&t, "oculus,hollywood-charger-status", false);
	if (at) {
		drop_prop(&t, at, "oculus,pack-age-state");
		set(cell, w->pack_age);
		why = "the device tree has no room";
		if (w->pack_age >= 0 && w->pack_age <= 4 && !put_prop(&t, at, "oculus,pack-age-state", cell, 4))
			goto done;
	}
	why = w->storage_power_cycle ? power_cycle(&t) : NULL;
	if (why)
		goto done;
	n = 40 + t.nrsv + t.nst + t.nstr;
	why = "the device tree is too large";
	if (n > TREE_MAX || !(p = calloc(1, n)))
		goto done;
	set(p, 0xd00dfeed), set(p + 4, n), set(p + 8, 40 + t.nrsv), set(p + 12, 40 + t.nrsv + t.nst), set(p + 16, 40);
	set(p + 20, 17), set(p + 24, t.last_comp), set(p + 28, t.cpu), set(p + 32, t.nstr), set(p + 36, t.nst);
	memcpy(p + 40, t.rsv, t.nrsv);
	memcpy(p + 40 + t.nrsv, t.st, t.nst);
	memcpy(p + 40 + t.nrsv + t.nst, t.str, t.nstr);
	*out = (struct buf){ p, n };
	why = NULL;
done:
	free(t.st), free(t.str);
	return why;
}
