/* SPDX-License-Identifier: GPL-2.0 */
/* The kernel's names that msm_frame_clock.c uses, for a program on the host. */
#ifndef KSHIM_H
#define KSHIM_H
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define NSEC_PER_MSEC 1000000ULL
#define NSEC_PER_SEC 1000000000ULL
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define max_t(t, a, b) max((t)(a), (t)(b))
#define div64_ul(a, b) ((u64)(a) / (b))
#endif
