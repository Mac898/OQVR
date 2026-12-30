// SPDX-License-Identifier: GPL-2.0
/* The frame clock's decisions, one situation after the other. */
#include <stdio.h>
#include <string.h>

#include "kshim.h"
#include "msm_frame_clock.h"

static const unsigned long freqs[] = { 305000000, 400000000, 441600000, 490000000, 525000000, 587000000 };
#define N 6
#define TOP freqs[N - 1]
#define POLL_US 50000

static struct msm_frame_clock fc;
static unsigned long cur;
static u64 now;
static int bad;

static void
check(bool ok, const char *what)
{
	printf("%s %s (%lu MHz)\n", ok ? "ok" : "not ok", what, cur / 1000000);
	bad += !ok;
}

static void
report(u32 period, u32 budget, bool late)
{
	const struct msm_frame_clock_report r = { period, budget, late };

	msm_frame_clock_report(&fc, &r, freqs, N, cur, now);
}

/* A sample after a poll, of work that keeps the GPU busy for share of the time at the top clock */
static unsigned long
sample(double share)
{
	double busy = share * TOP / cur;

	now += POLL_US * 1000ULL;
	return msm_frame_clock_target(&fc, freqs, N, cur, (busy < 1 ? busy : 1) * POLL_US, POLL_US, now);
}

/* s seconds of it with reports; the lowest clock used */
static unsigned long
run(double share, double s, u32 period, u32 budget)
{
	unsigned long lowest = ~0UL;

	for (int i = 0; i < s * 20; i++) {
		report(period, budget, false);
		cur = sample(share);
		lowest = min(lowest, cur);
	}
	return lowest;
}

static void
start(void)
{
	memset(&fc, 0, sizeof(fc));
	cur = TOP;
	now = NSEC_PER_SEC;
}

int
main(void)
{
	start();
	check(sample(0.5) == 0, "no report: no opinion");

	run(0.48, 5, 8333, 5833);
	check(cur == 441600000, "nearly half of the top clock's time, 70 % to use");
	unsigned long was = cur;
	run(0.48, 60, 8333, 5833);
	check(cur == was, "it stays there");
	report(8333, 5833, false);
	cur = sample(0.68);
	check(cur == TOP, "more work: up as far as needed in one sample");

	start();
	unsigned long before = cur;
	int step = 0, steps = 0;
	for (int i = 0; i < 100; i++) {
		report(8333, 5833, false);
		cur = sample(0.1);
		if (cur != before) {
			int a = 0, b = 0;
			while (freqs[a] != before) a++;
			while (freqs[b] != cur) b++;
			step = max(step, a - b);
			steps++;
		}
		before = cur;
	}
	check(cur == freqs[0] && step == 1 && steps == N - 1, "hardly any work: down to the lowest, one step at a time");

	run(0.48, 5, 8333, 4166);
	check(cur == TOP, "half of the refresh to use: the top clock");

	start();
	run(0.48, 5, 8333, 5833);
	was = cur;
	report(8333, 5833, true);
	cur = sample(0.48);
	check(cur == TOP, "a late picture: the top clock at once");
	check(run(0.48, 9.5, 8333, 5833) > was, "not back to that clock for 10 s");
	run(0.48, 5, 8333, 5833);
	check(cur == was, "but after them");
	report(8333, 5833, true);
	cur = sample(0.48);
	check(run(0.48, 18, 8333, 5833) > was, "late again: longer");

	start();
	for (int i = 0; i < 100; i++) {
		report(8333, 5833, true);
		cur = sample(0.95);
	}
	check(cur == TOP && fc.avoid_ns == 0, "always late at the top clock: it stays there and blames none");

	start();
	run(0.48, 5, 8333, 5833);
	for (int i = 0; i < 4; i++) {
		sample(0.48);
	}
	check(sample(0.48) == 0 && sample(0.48) == 0 && fc.lapses == 1, "the reports stop: no opinion within 0.3 s");

	start();
	run(1.0, 1, 100000, 100000);
	check(cur == TOP, "a load that is busy all the time");
	start();
	report(8333, 5833, false);
	check(msm_frame_clock_target(&fc, freqs, N, cur, 0, 0, now) == TOP, "an empty sample changes nothing");

	printf("%s\n", bad ? "FAILED" : "all passed");
	return bad != 0;
}
