/* SPDX-License-Identifier: GPL-2.0 */
/* Userspace stand-ins for the kernel facilities the syncboss checks and their KUnit cases use. */
#ifndef KSHIM_H
#define KSHIM_H
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;

#define ENOTSUPP 524
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define max_t(t, a, b) ((t)(a) > (t)(b) ? (t)(a) : (t)(b))
#define clamp_t(t, v, lo, hi) min_t(t, max_t(t, v, lo), hi)
#define abs(x) ({ __typeof__(x) __x = (x); __x < 0 ? -__x : __x; })

static inline u16 get_unaligned_le16(const void *p)
{ const u8 *b = p; return (u16)(b[0] | b[1] << 8); }
static inline u32 get_unaligned_le32(const void *p)
{ const u8 *b = p; return (u32)b[0] | (u32)b[1] << 8 | (u32)b[2] << 16 | (u32)b[3] << 24; }
static inline u64 get_unaligned_le64(const void *p)
{ const u8 *b = p; return (u64)get_unaligned_le32(b) | (u64)get_unaligned_le32(b + 4) << 32; }
static inline void put_unaligned_le32(u32 v, void *p)
{ u8 *b = p; b[0] = v; b[1] = v >> 8; b[2] = v >> 16; b[3] = v >> 24; }
static inline void put_unaligned_le64(u64 v, void *p)
{ put_unaligned_le32((u32)v, p); put_unaligned_le32(v >> 32, (u8 *)p + 4); }

/* As the kernel's: equal, or equal but for one trailing newline on either side */
static inline bool sysfs_streq(const char *s1, const char *s2)
{
	while (*s1 && *s1 == *s2) {
		s1++;
		s2++;
	}
	if (*s1 == *s2)
		return true;
	if (!*s1 && *s2 == '\n' && !s2[1])
		return true;
	if (*s1 == '\n' && !s1[1] && !*s2)
		return true;
	return false;
}

/* KUnit */
struct kunit { const char *name; int failed; };
extern unsigned long kshim_checks;
#define KSHIM_CHECK(test, cond, fmt, ...) do {					\
	kshim_checks++;								\
	if (!(cond)) {								\
		(test)->failed = 1;						\
		fprintf(stderr, "  FAIL %s:%d: %s " fmt "\n", __FILE__,	\
			__LINE__, #cond, ##__VA_ARGS__);			\
	}									\
} while (0)
#define KSHIM_CMP(t, a, op, b) KSHIM_CHECK(t, (long long)(a) op (long long)(b), "(%lld vs %lld)", \
					   (long long)(a), (long long)(b))
#define KUNIT_EXPECT_TRUE(t, c) KSHIM_CHECK(t, (c), "")
#define KUNIT_EXPECT_FALSE(t, c) KSHIM_CHECK(t, !(c), "")
#define KUNIT_EXPECT_EQ(t, a, b) KSHIM_CMP(t, a, ==, b)
#define KUNIT_EXPECT_NE(t, a, b) KSHIM_CMP(t, a, !=, b)
#define KUNIT_EXPECT_LE(t, a, b) KSHIM_CMP(t, a, <=, b)
#define KUNIT_EXPECT_LT(t, a, b) KSHIM_CMP(t, a, <, b)
#define KUNIT_EXPECT_GT(t, a, b) KSHIM_CMP(t, a, >, b)
#define KUNIT_EXPECT_GE(t, a, b) KSHIM_CMP(t, a, >=, b)
#define KUNIT_EXPECT_STREQ(t, a, b) KSHIM_CHECK(t, !strcmp((a), (b)), "(\"%s\" vs \"%s\")", (a), (b))
struct kunit_case { void (*run)(struct kunit *); const char *name; };
#define KUNIT_CASE(f) { .run = f, .name = #f }
struct kunit_suite {
	const char *name;
	int (*init)(struct kunit *);
	struct kunit_case *test_cases;
};
#define kunit_test_suite(s) struct kunit_suite *kshim_suite = &(s)
#endif
