/* SPDX-License-Identifier: GPL-2.0 */
/* Userspace stand-ins for the kernel facilities the charger keepalive's decisions and their KUnit cases use. */
#ifndef KSHIM_H
#define KSHIM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define MODULE_DESCRIPTION(s)
#define MODULE_LICENSE(s)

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
#define KUNIT_EXPECT_NULL(t, p) KSHIM_CHECK(t, (p) == NULL, "")
#define KUNIT_EXPECT_NOT_NULL(t, p) KSHIM_CHECK(t, (p) != NULL, "")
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
