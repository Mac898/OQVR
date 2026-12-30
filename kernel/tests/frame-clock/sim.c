// SPDX-License-Identifier: GPL-2.0
/*
 * sim FRAMES: plays recorded GPU times through the frame clock and through simple_ondemand.
 *
 * The model: a client starts its pass PHASE after a vblank; the compositor wakes up its measured time and margin before
 * the next one, takes the client's picture if its pass is done and draws, in front of what is left of the client's. A
 * picture is late if the client's pass isn't done at the wake-up, or the compositor's at the vblank. A pass takes its
 * recorded time at the top clock; at a lower one the share CORE of it grows as the clock falls and the rest stays. What it
 * leaves out: the work of others, and that memory gets slower with some of the clocks.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kshim.h"
#include "msm_frame_clock.h"

static const unsigned long freqs[] = { 305000000, 400000000, 441600000, 490000000, 525000000, 587000000 };
#define N 6
#define PERIOD_MS 8.333
#define MARGIN_MS 2.5
#define POLL_MS 50.0
/* From the wake-up to the submit and from the GPU's end to the commit */
#define CPU_MS 0.6

static double (*frames)[2];
static int count;

static double
stretch(int level, double core)
{
	return core * freqs[N - 1] / freqs[level] + (1 - core);
}

static int
level_of(unsigned long f)
{
	int i = 0;

	while (i < N - 1 && freqs[i] < f)
		i++;
	return i;
}

static void
play(int governor, double core, double phase)
{
	static struct msm_frame_clock fc;
	double busy = 0, since = 0, took[32] = { 0 }, at[N] = { 0 };
	int level = N - 1, late = 0, changes = 0;

	memset(&fc, 0, sizeof(fc));
	for (int i = 0; i < count; i++) {
		const double k = stretch(level, core), client = frames[i][0] * k, own = frames[i][1] * k;
		/* The pacer plans with the third longest of the last 32 frames */
		double top[3] = { 0 };
		for (int j = 0; j < 32; j++) {
			if (took[j] > top[0])
				top[2] = top[1], top[1] = top[0], top[0] = took[j];
			else if (took[j] > top[1])
				top[2] = top[1], top[1] = took[j];
			else if (took[j] > top[2])
				top[2] = took[j];
		}
		const double plan = min(top[2] + MARGIN_MS, PERIOD_MS * 15 / 16);
		const double wake = PERIOD_MS - plan;
		const bool l = phase + client > wake || own + CPU_MS > plan;
		const u64 now = (u64)((i + 1) * PERIOD_MS * 1e6);
		took[i % 32] = own + CPU_MS;
		late += l;
		busy += min(client + own, PERIOD_MS);
		since += PERIOD_MS;
		at[level] += PERIOD_MS;

		const struct msm_frame_clock_report r = { PERIOD_MS * 1000, (PERIOD_MS - MARGIN_MS) * 1000, l };
		msm_frame_clock_report(&fc, &r, freqs, N, freqs[level], now);
		if (governor < 0 && (since >= POLL_MS || l)) {
			const int to = level_of(msm_frame_clock_target(&fc, freqs, N, freqs[level], busy * 1000,
								       since * 1000, now));
			changes += to != level;
			level = to;
			busy = since = 0;
		} else if (governor == N && since >= POLL_MS) {
			const double share = busy / since;
			int to = level;
			if (share > 0.5)
				to = N - 1;
			else if (share <= 0.4)
				to = level_of(share * freqs[level] / 0.45);
			changes += to != level;
			level = to;
			busy = since = 0;
		} else if (governor >= 0 && governor < N) {
			level = governor;
		}
	}

	if (governor < 0)
		printf("  frame clock     ");
	else if (governor == N)
		printf("  simple_ondemand ");
	else
		printf("  fixed %3lu MHz   ", freqs[governor] / 1000000);
	printf("late %5d of %d, %4d changes, %% at", late, count, changes);
	double mean = 0;
	for (int i = 0; i < N; i++) {
		mean += at[i] * freqs[i] / 1e6 / (count * PERIOD_MS);
		if (at[i] > 0)
			printf(" %lu: %.1f", freqs[i] / 1000000, 100 * at[i] / (count * PERIOD_MS));
	}
	printf(", mean %.0f MHz\n", mean);
}

int
main(int argc, char **argv)
{
	FILE *f = argc > 1 ? fopen(argv[1], "r") : NULL;
	double a, b;

	if (!f)
		return 1;
	while (fscanf(f, "%lf %lf", &a, &b) == 2) {
		frames = realloc(frames, (count + 1) * sizeof(*frames));
		frames[count][0] = a;
		frames[count++][1] = b;
	}
	fclose(f);
	for (double core = 1.0; core > 0.4; core -= 0.5) {
		for (double phase = -2; phase < 0.6; phase += 0.5) {
			printf("%s: %.0f %% of the work waits for the core, the client starts %.1f ms after the vblank\n",
			       argv[1], core * 100, phase);
			play(N, core, phase);
			play(-1, core, phase);
			for (int g = N - 1; g >= 1; g--)
				play(g, core, phase);
		}
	}
	free(frames);
	return 0;
}
