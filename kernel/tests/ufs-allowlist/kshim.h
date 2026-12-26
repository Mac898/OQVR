/* SPDX-License-Identifier: GPL-2.0 */
/* Userspace stand-ins for the few kernel facilities the allowlist code uses. */
#ifndef KSHIM_H
#define KSHIM_H
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

typedef uint8_t u8;
typedef uint8_t __u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint16_t __be16;
typedef uint32_t __be32;
typedef uint64_t __be64;
typedef u64 sector_t;
#define U64_MAX UINT64_MAX
#define __LITTLE_ENDIAN_BITFIELD 1

#define IS_ENABLED(x) 0
#define IS_REACHABLE(x) 0
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

#define check_add_overflow(a, b, d) __builtin_add_overflow(a, b, d)
static inline bool is_power_of_2(unsigned long n) { return n && !(n & (n - 1)); }

static inline void sort(void *base, size_t num, size_t size,
			int (*cmp)(const void *, const void *), void *swap)
{
	(void)swap;
	qsort(base, num, size, cmp);
}

static inline u16 get_unaligned_be16(const void *p)
{ const u8 *b = p; return (u16)(b[0] << 8 | b[1]); }
static inline u32 get_unaligned_be32(const void *p)
{ const u8 *b = p; return (u32)b[0] << 24 | (u32)b[1] << 16 | (u32)b[2] << 8 | b[3]; }
static inline u64 get_unaligned_be64(const void *p)
{ const u8 *b = p; return (u64)get_unaligned_be32(b) << 32 | get_unaligned_be32(b + 4); }
static inline void put_unaligned_be16(u16 v, void *p)
{ u8 *b = p; b[0] = v >> 8; b[1] = v; }
static inline void put_unaligned_be32(u32 v, void *p)
{ u8 *b = p; b[0] = v >> 24; b[1] = v >> 16; b[2] = v >> 8; b[3] = v; }
static inline void put_unaligned_be64(u64 v, void *p)
{ put_unaligned_be32(v >> 32, p); put_unaligned_be32((u32)v, (u8 *)p + 4); }

/* KUnit */
struct kunit { const char *name; int failed; };
extern unsigned long kshim_checks;
#define KSHIM_CHECK(test, cond, fatal, fmt, ...) do {				\
	kshim_checks++;								\
	if (!(cond)) {								\
		(test)->failed = 1;						\
		fprintf(stderr, "  FAIL %s:%d: %s " fmt "\n", __FILE__,	\
			__LINE__, #cond, ##__VA_ARGS__);			\
		fatal;								\
	}									\
} while (0)
#define KUNIT_EXPECT_TRUE(t, c) KSHIM_CHECK(t, (c), (void)0, "")
#define KUNIT_EXPECT_FALSE(t, c) KSHIM_CHECK(t, !(c), (void)0, "")
#define KUNIT_EXPECT_FALSE_MSG(t, c, fmt, ...) KSHIM_CHECK(t, !(c), (void)0, fmt, ##__VA_ARGS__)
#define KUNIT_EXPECT_EQ(t, a, b) KSHIM_CHECK(t, (a) == (b), (void)0, "(%lld vs %lld)", (long long)(a), (long long)(b))
#define KUNIT_EXPECT_PTR_EQ(t, a, b) KSHIM_CHECK(t, (a) == (b), (void)0, "")
#define KUNIT_EXPECT_NULL(t, a) KSHIM_CHECK(t, (a) == NULL, (void)0, "")
#define KUNIT_ASSERT_EQ(t, a, b) KSHIM_CHECK(t, (a) == (b), return 0, "(%lld vs %lld)", (long long)(a), (long long)(b))
struct kunit_case { void (*run)(struct kunit *); const char *name; };
#define KUNIT_CASE(f) { .run = f, .name = #f }
struct kunit_suite {
	const char *name;
	int (*init)(struct kunit *);
	struct kunit_case *test_cases;
};
#define kunit_test_suite(s) struct kunit_suite *kshim_suite = &(s)
#endif
