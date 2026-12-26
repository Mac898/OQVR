/* SPDX-License-Identifier: GPL-2.0-only */
/* Userspace shim: just enough of the kernel and of kgsl for the walks
 * in kgsl_secmap.h and pool_secmap.h. */
#ifndef SECMAP_SHIM_H
#define SECMAP_SHIM_H
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef unsigned long long u64;
typedef u64 phys_addr_t;
#define PAGE_SIZE 4096UL
#define PAGE_MASK (~(PAGE_SIZE - 1))
#define GENMASK_ULL(h, l) ((~0ULL >> (63 - (h))) & (~0ULL << (l)))
#define DIV_ROUND_UP(a, b) (((a) + (b) - 1) / (b))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define READ_ONCE(x) (x)
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define pr_info(...) printf("    " __VA_ARGS__)
#define kbasename(p) (p)

struct list_head { struct list_head *next, *prev; };
#define LIST_INIT(l) ((l)->next = (l)->prev = (l))
static inline void list_add_tail(struct list_head *n, struct list_head *h)
{
	n->prev = h->prev;
	n->next = h;
	h->prev->next = n;
	h->prev = n;
}
#define list_for_each_entry(p, h, m) \
	for (p = container_of((h)->next, __typeof__(*p), m); &p->m != (h); \
	     p = container_of(p->m.next, __typeof__(*p), m))
typedef struct { int x; } spinlock_t;
struct mutex { int x; };
#define spin_lock(l) ((void)(l))
#define spin_unlock(l) ((void)(l))
#define spin_lock_irqsave(l, f) ((void)(l), (f) = 0)
#define spin_unlock_irqrestore(l, f) ((void)(l), (void)(f))
#define mutex_lock(l) ((void)(l))
#define mutex_unlock(l) ((void)(l))
typedef struct { long v; } atomic_long_t;
#define atomic_long_read(a) ((a)->v)
void msleep(unsigned int ms);

/* kgsl: a buffer is one run of memory */
struct page { phys_addr_t pa; };
#define page_to_phys(p) ((p)->pa)
struct sg_table { phys_addr_t pa; unsigned long len; };
#define KGSL_MEMFLAGS_SECURE 8ULL
#define KGSL_MEMFLAGS_USERMEM_MASK 0xe0
struct kgsl_memdesc { struct sg_table *sgt; u64 flags; };
struct kgsl_global_memdesc { struct kgsl_memdesc memdesc; struct list_head node; };
struct kgsl_mem_entry { struct kgsl_memdesc memdesc; };
struct idr { struct kgsl_mem_entry *e[8]; };
#define idr_for_each_entry(idr, p, id) \
	for (id = 0; id < 8; id++) if (!((p) = (idr)->e[id])) ; else
struct kgsl_process_private { struct list_head list; spinlock_t mem_lock; struct idr mem_idr; };
struct kgsl_pagetable { void *priv; };
struct kgsl_device { struct list_head globals; struct { struct kgsl_pagetable *securepagetable; } mmu; };
struct kgsl_driver {
	struct kgsl_device *devp[1];
	struct list_head process_list;
	spinlock_t proclist_lock;
	struct { atomic_long_t secure; } stats;
};

/* the device tree's /reserved-memory */
struct device_node { const char *full_name; bool reg, size, off; };
struct reserved_mem { phys_addr_t base, size; };
struct device_node *of_find_node_by_path(const char *path);
struct device_node *next_node(struct device_node *prev);
#define for_each_child_of_node(parent, np) for (np = next_node(NULL); np; np = next_node(np))
#define of_find_property(np, name, len) (!strcmp(name, "reg") ? (np)->reg : (np)->size)
#define of_device_is_available(np) (!(np)->off)
#define of_node_put(np) ((void)(np))
struct reserved_mem *of_reserved_mem_lookup(struct device_node *np);
#endif
