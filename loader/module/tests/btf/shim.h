/* SPDX-License-Identifier: GPL-2.0-only */
/* Userspace shim: just enough of the kernel API for selfcheck.c's BTF code. */
#ifndef QKX_SHIM_H
#define QKX_SHIM_H
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef unsigned long long u64;
typedef int32_t s32; typedef long long s64; typedef int16_t s16;
typedef struct { int counter; } atomic_t;
struct bus_type { const char *name; };
struct key_type { const char *name; };
struct module;
struct mutex { int x; };
extern struct mutex module_mutex;
#define __iomem
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define GFP_KERNEL 0
#define O_RDONLY_ 0
#define pr_info(...) printf(__VA_ARGS__)
#define pr_emerg(...) printf(__VA_ARGS__)
#define IS_ERR(p) ((p) == NULL)
#define PTR_ERR(p) (-ENOENT)
#define E2BIG_ E2BIG
static inline void *kzalloc(size_t n, int f) { (void)f; return calloc(1, n); }
static inline void *kmalloc(size_t n, int f) { (void)f; return malloc(n); }
static inline void kfree(const void *p) { free((void *)p); }
static inline void *vzalloc(size_t n) { return calloc(1, n); }
static inline void vfree(const void *p) { free((void *)p); }
static inline size_t array_size(size_t a, size_t b) { return a * b; }
static inline void mutex_lock(struct mutex *m) { (void)m; }
static inline void mutex_unlock(struct mutex *m) { (void)m; }
struct file { FILE *fp; long size; };
struct inode { long size; };
static inline struct file *filp_open(const char *p, int fl, int m)
{
	struct file *f; struct stat st; FILE *fp; (void)fl; (void)m;
	if (getenv("QKX_BTF")) p = getenv("QKX_BTF");	/* another kernel's BTF */
	fp = fopen(p, "rb");
	if (!fp) return NULL;
	f = calloc(1, sizeof(*f)); f->fp = fp;
	/* sysfs reports the bin attribute size as st_size */
	f->size = stat(p, &st) ? 0 : st.st_size; return f;
}
static inline void filp_close(struct file *f, void *x) { (void)x; fclose(f->fp); free(f); }
#define file_inode(f) ((struct inode *)&(f)->size)
#define i_size_read(i) ((i)->size)
static inline int qkx_read(struct file *f, void *buf, size_t size, loff_t *pos)
{
	size_t n = fread(buf, 1, size, f->fp); *pos += n; return n == size ? 0 : -EIO;
}
#endif
