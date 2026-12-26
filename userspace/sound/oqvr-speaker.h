/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The headset speaker's sound: its protection, always there, and its tuning, which can be off. Stereo, one sample at a
 * time, no allocation, no I/O. User: oqvr-speaker.c.
 *
 *   in - level - high-pass 60 Hz - bass shelf - treble shelf - cuts -+- sliding high-pass - mean limiter - last limiter - out
 *    +- harmonics of the bass the speaker cannot play --------------+
 *
 * What bounds the speaker. The limits are constants of this file, no setting reaches them:
 *   peak   the output never passes OT_PEAK of digital full scale.
 *   low    a curve over the frequency, the highest steady peak of a tone at the amplifier's input relative to the codec
 *          DAC's full scale (the limit in the digital signal is that less the DAC's volume). It is the lower of two:
 *            travel   OT_TRAVEL_DB at OT_TRAVEL_HZ, rising with the frequency, since the cone travels less for the same
 *                     level: 6 dB an octave, turning to 12 above OT_TRAVEL_KNEE
 *            cap      where the line would allow too much: OT_CAP_DB around OT_CAP_HZ, opening gently to both sides
 *          Each is held by a filter with the inverse of its curve, whose output may not pass one level: so it holds for
 *          any sound, not only for tones. OT_MARGIN_DB lowers the whole curve.
 *          The start of a sound may pass the travel curve by OT_START for OT_START_S; the next start is after the
 *          bass has fallen to half its limit.
 *          The sliding high-pass does the work: its corner rises until what is left keeps the travel curve, so loud bass
 *          loses its deepest part and the rest of the sound stays as loud as it was. The last limiter turns everything
 *          down for what that lets through.
 *   mean   the long-term mean of the power at the amplifier (OT_MEAN_DB): the voice coil's heat. It takes about a second
 *          to act, so a loud sound after a pause passes above it at first.
 * The DAC volume the caller does not know counts as 0 dB, which gives the lowest limits.
 *
 * Every change (the tuning on or off, a value, the volume) moves over OT_RAMP_S. The tuning off is the same path with
 * flat shelves, no cuts, no harmonics and no level change. Bypassed, for an output that is not the speaker, the input
 * passes unchanged but for the delay. The delay is always OT_DELAY samples.
 */
#ifndef OQVR_SPEAKER_H
#define OQVR_SPEAKER_H

#include <math.h>
#include <stddef.h>
#include <string.h>

#define OT_LOOK 64		/* the last limiter's look-ahead, samples: 1.3 ms */
#define OT_LAG 128		/* what its filters lag behind the sound, about */
#define OT_DELAY (OT_LOOK + OT_LAG)
#define OT_PEAK 0.891251	/* -1 dB */
/*
 * The fixed high-pass, fourth order. The sliding one and the travel line hold loud bass, so this one has to take away only
 * what is below them. Higher, it takes from quiet music what the line allows (at 70 Hz: 5 dB at 63 Hz, not 2) and delays
 * the bass more; lower, more that the speaker cannot play moves the sliding one.
 */
#define OT_LOW_HZ 60
#define OT_MARGIN_DB 0.0
/*
 * The travel line: OT_TRAVEL_DB at OT_TRAVEL_HZ, 6 dB an octave, 12 above OT_TRAVEL_KNEE; level below OT_TRAVEL_LOW, where
 * the high-pass leaves nothing: held further down, its filter answers later and the limiter with it.
 */
#define OT_TRAVEL_DB (-12.0)
#define OT_TRAVEL_HZ 100
#define OT_TRAVEL_LOW 20
#define OT_TRAVEL_KNEE 150
/* The cap: its lowest, where that is, and its width (3 dB more at 294 and 850 Hz). */
#define OT_CAP_DB (-12.0)
#define OT_CAP_HZ 500
#define OT_CAP_Q 0.9
#define OT_START 1.7	/* 4.6 dB: the first half wave gets a little past its limiter, within 6 dB in all */
#define OT_START_S 0.025	/* and 10 ms to come down */
/* The sliding high-pass: second order, its corner's range and how fast it moves. */
#define OT_SLIDE_LO 40
#define OT_SLIDE_HI 250
#define OT_SLIDE_UP_S 0.006
#define OT_SLIDE_DOWN_S 0.2
#define OT_SLIDE_AIM 0.94	/* of the travel limit: the last limiter then has nothing to do */
#define OT_MEAN_DB (-15.0)
#define OT_RAMP_S 0.02
#define OT_CUTS 4

/* The taste, not the limits. Values outside the ranges are clamped by ot_set. All 0: nothing changed. */
struct ot_cut {
	double hz;		/* 200..12000 */
	double q;		/* 0.5..10: its width, HZ / Q */
	double db;		/* -12..0 */
};
struct ot_tuning {
	double bass;		/* 0..9 dB below 250 Hz */
	double harmonics;	/* 0..100 % */
	double treble;		/* -6..6 dB above 5 kHz */
	double level;		/* -12..0 dB on everything */
	struct ot_cut cut[OT_CUTS];
};

struct ot_bq { double b0, b1, b2, a1, a2; };
struct ot_st { double z1, z2; };

/* The gain for the sample OT_LOOK later: the lowest need in the window, then its average. */
struct ot_lim {
	double need[OT_LOOK], hold[OT_LOOK];
	double low, cur, sum, release;
	int i;
};

struct ot_chan {
	struct ot_st prot[2], bass, treble, cut[OT_CUTS], hin[2], hout[3], slide, travel, band;
	double env;
	double lag[OT_LAG], out[OT_LOOK];
};

/* What moves while sound plays; from OT_CUT on, the cuts' three values each. */
enum { OT_BASS, OT_HARM, OT_TREBLE, OT_LEVEL, OT_VOLUME, OT_CUT, OT_VALS = OT_CUT + 3 * OT_CUTS };

struct ot {
	double rate;
	struct ot_bq prot[2], bass, treble, cut[OT_CUTS], hin, hout_hp, hout_lp, travel, band;
	double now[OT_VALS], to[OT_VALS], step[OT_VALS];	/* dB, but OT_HARM: 0..1 */
	int ramp, left;
	double bass_gain, level, env_rel;
	double travel_cap, band_cap, mean_cap2;
	double mean2, mean_k;
	double corner, up, down;	/* the sliding high-pass: Hz, and a step of its logarithm */
	double travel_env, started;	/* started: seconds the travel curve has been passed for */
	struct ot_lim lim;
	struct ot_chan c[2];
	double dry[2][OT_DELAY], dry_w;
	int bypass, il, ig, id;
};

static inline double ot_clamp(double v, double lo, double hi)
{
	return v >= lo ? (v <= hi ? v : hi) : lo;	/* not a number: lo */
}

static inline double ot_max(double a, double b)
{
	return a > b ? a : b;
}

static inline double ot_db(double db)
{
	return pow(10, db / 20);
}

static inline double ot_run(const struct ot_bq *f, struct ot_st *s, double x)
{
	double y = f->b0 * x + s->z1;

	s->z1 = f->b1 * x - f->a1 * y + s->z2;
	s->z2 = f->b2 * x - f->a2 * y;
	return y;
}

static inline struct ot_bq ot_pass(double rate, double hz, double q, int high)
{
	double w = 2 * M_PI * hz / rate, c = cos(w), al = sin(w) / (2 * q), a0 = 1 + al;
	double b = high ? (1 + c) / 2 : (1 - c) / 2;

	return (struct ot_bq){ b / a0, (high ? -2 : 2) * b / a0, b / a0, -2 * c / a0, (1 - al) / a0 };
}

/* A shelf of DB above HZ, or below it. 0 dB: the signal unchanged. */
static inline struct ot_bq ot_shelf(double rate, double hz, double db, int high)
{
	double A = pow(10, db / 40), w = 2 * M_PI * hz / rate, c = high ? cos(w) : -cos(w), m = high ? -2 : 2;
	double s = 2 * sqrt(A) * sin(w) * M_SQRT1_2, a0 = (A + 1) - (A - 1) * c + s;

	return (struct ot_bq){
		A * ((A + 1) + (A - 1) * c + s) / a0, m * A * ((A - 1) + (A + 1) * c) / a0,
		A * ((A + 1) + (A - 1) * c - s) / a0, -m * ((A - 1) - (A + 1) * c) / a0,
		((A + 1) - (A - 1) * c - s) / a0 };
}

/* DB at HZ alone, HZ / Q wide. 0 dB: the signal unchanged. */
static inline struct ot_bq ot_bell(double rate, double hz, double q, double db)
{
	double A = pow(10, db / 40), w = 2 * M_PI * hz / rate, al = sin(w) / (2 * q), a0 = 1 + al / A;

	return (struct ot_bq){ (1 + al * A) / a0, -2 * cos(w) / a0, (1 - al * A) / a0, -2 * cos(w) / a0, (1 - al / A) / a0 };
}

/* 1 at HZ, falling to both sides. */
static inline struct ot_bq ot_middle(double rate, double hz, double q)
{
	double w = 2 * M_PI * hz / rate, al = sin(w) / (2 * q), a0 = 1 + al;

	return (struct ot_bq){ al / a0, 0, -al / a0, -2 * cos(w) / a0, (1 - al) / a0 };
}

/* 1 at HZ, falling by 6 dB an octave from LOW on and by 12 from KNEE on: how far a tone moves the cone. */
static inline struct ot_bq ot_line(double rate, double hz, double low, double knee)
{
	double w = tan(M_PI * low / rate), v = tan(M_PI * knee / rate), p = (w - 1) / (1 + w), q = (v - 1) / (1 + v);
	double b = hypot(1, hz / low) * hypot(1, hz / knee) * w / (1 + w) * v / (1 + v);

	return (struct ot_bq){ b, 2 * b, b, p + q, p * q };
}

/* A second-order high-pass whose corner may move with every sample. */
static inline double ot_slide(double rate, double hz, struct ot_st *s, double x)
{
	double g = M_PI * hz / rate, k = M_SQRT2;	/* g: tan of it, which is the same this far down */
	double h = (x - (g + k) * s->z1 - s->z2) / (1 + g * (g + k)), b = g * h + s->z1, l = g * b + s->z2;

	s->z1 = b + g * h;
	s->z2 = l + g * b;
	return h;
}

static inline void ot_lim_reset(struct ot_lim *l, double rate, double release_s)
{
	int i;

	for (i = 0; i < OT_LOOK; i++)
		l->need[i] = l->hold[i] = 1;
	l->low = l->cur = 1;
	l->sum = OT_LOOK;
	l->release = 1 - exp(-1 / (release_s * rate));
	l->i = 0;
}

/* The gain that keeps PEAK at CAP. */
static inline double ot_need(double peak, double cap)
{
	return peak > cap ? cap / peak : 1;
}

static inline double ot_lim_gain(struct ot_lim *l, double need)
{
	double gone = l->need[l->i];
	int i;

	l->need[l->i] = need;
	if (need <= l->low)
		l->low = need;
	else if (gone <= l->low)
		/* the lowest left the window: the next one */
		for (l->low = need, i = 0; i < OT_LOOK; i++)
			l->low = l->low < l->need[i] ? l->low : l->need[i];
	l->cur += (1 - l->cur) * l->release;
	if (l->cur > l->low)
		l->cur = l->low;
	l->sum += l->cur - l->hold[l->i];
	l->hold[l->i] = l->cur;
	if (++l->i == OT_LOOK) {
		/* no rounding error is carried on */
		l->i = 0;
		for (l->sum = 0, i = 0; i < OT_LOOK; i++)
			l->sum += l->hold[i];
	}
	return l->sum / OT_LOOK;
}

/* The filters and limits for the values as they are now. */
static inline void ot_values(struct ot *o)
{
	const double *c = &o->now[OT_CUT];
	int i;

	o->bass = ot_shelf(o->rate, 250, o->now[OT_BASS], 0);
	o->treble = ot_shelf(o->rate, 5000, o->now[OT_TREBLE], 1);
	for (i = 0; i < OT_CUTS; i++, c += 3)
		o->cut[i] = ot_bell(o->rate, c[0], c[1], c[2]);
	o->bass_gain = ot_db(o->now[OT_BASS]);
	o->level = ot_db(o->now[OT_LEVEL]);
	o->travel_cap = ot_db(OT_TRAVEL_DB - OT_MARGIN_DB - o->now[OT_VOLUME]);
	o->band_cap = ot_db(OT_CAP_DB - OT_MARGIN_DB - o->now[OT_VOLUME]);
	o->mean_cap2 = pow(10, (OT_MEAN_DB - o->now[OT_VOLUME]) / 10);
}

/* The sound so far forgotten, and every value where it was going. */
static inline void ot_reset(struct ot *o)
{
	memset(o->c, 0, sizeof(o->c));
	memset(o->dry, 0, sizeof(o->dry));
	ot_lim_reset(&o->lim, o->rate, 0.08);
	o->mean2 = o->travel_env = o->started = 0;
	o->corner = OT_SLIDE_LO;
	o->il = o->ig = o->id = 0;
	memcpy(o->now, o->to, sizeof(o->now));
	o->left = 0;
	o->dry_w = o->bypass;
	ot_values(o);
}

/* The tuning T (ON) or none, and the DAC's volume in dB: 0 its full scale; above it or not a number counts as 0. */
static inline void ot_set(struct ot *o, int on, struct ot_tuning t, double volume)
{
	double to[OT_VALS] = {
		[OT_BASS] = on ? ot_clamp(t.bass, 0, 9) : 0,
		[OT_HARM] = on ? ot_clamp(t.harmonics, 0, 100) / 100 : 0,
		[OT_TREBLE] = on ? ot_clamp(t.treble, -6, 6) : 0,
		[OT_LEVEL] = on ? ot_clamp(t.level, -12, 0) : 0,
		[OT_VOLUME] = volume <= 0 ? ot_clamp(volume, -100, 0) : 0,
	};
	int i;

	for (i = 0; i < OT_CUTS; i++) {
		double *c = &to[OT_CUT + 3 * i], *now = &o->now[OT_CUT + 3 * i];

		c[2] = on ? ot_clamp(t.cut[i].db, -12, 0) : 0;
		/* one that goes stays where it is, one that comes starts at its place */
		c[0] = c[2] < 0 ? ot_clamp(t.cut[i].hz, 200, 12000) : now[0];
		c[1] = c[2] < 0 ? ot_clamp(t.cut[i].q, 0.5, 10) : now[1];
		if (now[2] == 0) {
			now[0] = c[0];
			now[1] = c[1];
		}
	}
	if (!memcmp(o->to, to, sizeof(to)))
		return;
	memcpy(o->to, to, sizeof(to));
	for (i = 0; i < OT_VALS; i++)
		o->step[i] = (to[i] - o->now[i]) / o->ramp;
	o->left = o->ramp;
}

static inline void ot_init(struct ot *o, double rate)
{
	int i;

	memset(o, 0, sizeof(*o));
	o->rate = rate;
	o->ramp = (int)(OT_RAMP_S * rate);
	/* Butterworth: below it the speaker makes no sound, only travel */
	o->prot[0] = ot_pass(rate, OT_LOW_HZ, 0.541196, 1);
	o->prot[1] = ot_pass(rate, OT_LOW_HZ, 1.306563, 1);
	o->hin = ot_pass(rate, 110, M_SQRT1_2, 0);
	o->hout_hp = ot_pass(rate, 110, M_SQRT1_2, 1);
	o->hout_lp = ot_pass(rate, 450, M_SQRT1_2, 0);
	o->travel = ot_line(rate, OT_TRAVEL_HZ, OT_TRAVEL_LOW, OT_TRAVEL_KNEE);
	o->band = ot_middle(rate, OT_CAP_HZ, OT_CAP_Q);
	o->up = 1 / (OT_SLIDE_UP_S * rate);
	o->down = 1 / (OT_SLIDE_DOWN_S * rate);
	for (i = 0; i < OT_CUTS; i++)
		o->to[OT_CUT + 3 * i] = o->to[OT_CUT + 3 * i + 1] = 1;
	o->env_rel = exp(-1 / (0.05 * rate));
	o->mean_k = 1 - exp(-1 / rate);
	ot_reset(o);
}

/* One frame in place. Any input is accepted; not a number counts as silence. */
static inline void ot_frame(struct ot *o, float *l, float *r)
{
	float *io[2] = { l, r };
	double dry[2], y[2], late[2], g, m, over, travel = 0, band = 0, power = 0;
	int k, i;

	if (o->left) {
		o->left--;
		for (k = 0; k < OT_VALS; k++)
			o->now[k] = o->left ? o->now[k] + o->step[k] : o->to[k];
		ot_values(o);
	}
	/* back to the speaker: protected at once */
	o->dry_w = o->bypass ? fmin(1, o->dry_w + 1. / o->ramp) : 0;

	for (k = 0; k < 2; k++) {
		struct ot_chan *c = &o->c[k];
		double x = isfinite(*io[k]) ? *io[k] : 0, in = ot_clamp(x, -8, 8) * o->level, s;

		dry[k] = o->dry[k][o->id];
		o->dry[k][o->id] = x;
		s = ot_run(&o->prot[1], &c->prot[1], ot_run(&o->prot[0], &c->prot[0], in));
		s = ot_run(&o->treble, &c->treble, ot_run(&o->bass, &c->bass, s));
		for (i = 0; i < OT_CUTS; i++)
			s = ot_run(&o->cut[i], &c->cut[i], s);
		if (o->now[OT_HARM] > 0) {
			/* The second and third harmonic of the bass at the bass's own level: the ear hears the missing tone. */
			double b = ot_run(&o->hin, &c->hin[1], ot_run(&o->hin, &c->hin[0], in)), t, h;

			c->env = ot_max(fabs(b), c->env * o->env_rel);
			t = c->env > 1e-6 ? b / c->env : 0;
			h = c->env * (0.6 * (2 * t * t - 1) + 0.4 * (4 * t * t * t - 3 * t));
			h = ot_run(&o->hout_hp, &c->hout[1], ot_run(&o->hout_hp, &c->hout[0], h));
			s += ot_run(&o->hout_lp, &c->hout[2], h) * o->now[OT_HARM] * o->bass_gain;
		}
		s = ot_slide(o->rate, o->corner, &c->slide, s);
		y[k] = s;
		power = ot_max(power, s * s);
		travel = ot_max(travel, fabs(ot_run(&o->travel, &c->travel, s)));
		band = ot_max(band, fabs(ot_run(&o->band, &c->band, s)));
	}
	if (++o->id == OT_DELAY)
		o->id = 0;

	o->mean2 += (power - o->mean2) * o->mean_k;
	m = o->mean2 > o->mean_cap2 ? sqrt(o->mean_cap2 / o->mean2) : 1;

	/* the corner follows what it lets through, before the mean limiter: neither follows the other */
	o->travel_env = ot_max(travel, o->travel_env * o->env_rel);
	over = o->travel_env / o->travel_cap;
	g = ot_clamp(over / OT_SLIDE_AIM - 1, -1, 2);
	o->corner = ot_clamp(o->corner * (1 + g * (g > 0 ? o->up : o->down)), OT_SLIDE_LO, OT_SLIDE_HI);

	/* a start: the whole allowance for OT_START_S, then gone within 10 ms, and back in 0.1 s once the bass has fallen */
	if (over > 1)
		o->started = fmin(o->started + 1 / o->rate, OT_START_S + 0.01);
	else if (over < 0.5)
		o->started = fmax(o->started - (OT_START_S + 0.01) / (0.1 * o->rate), 0);
	g = 1 + (OT_START - 1) * ot_clamp((OT_START_S + 0.01 - o->started) / 0.01, 0, 1);
	g = fmin(ot_need(travel * m, o->travel_cap * g), ot_need(band * m, o->band_cap));
	for (k = 0; k < 2; k++) {
		late[k] = o->c[k].lag[o->ig];
		o->c[k].lag[o->ig] = y[k] * m;
	}
	if (++o->ig == OT_LAG)
		o->ig = 0;
	g = ot_lim_gain(&o->lim, fmin(g, ot_need(ot_max(fabs(late[0]), fabs(late[1])), OT_PEAK)));
	for (k = 0; k < 2; k++) {
		struct ot_chan *c = &o->c[k];
		double out = ot_clamp(c->out[o->il] * g, -OT_PEAK, OT_PEAK);

		c->out[o->il] = late[k];
		*io[k] = o->dry_w * dry[k] + (1 - o->dry_w) * out;
	}
	if (++o->il == OT_LOOK)
		o->il = 0;
}

/* Once a block: a decayed tail does not run on in denormal numbers. */
static inline void ot_settle(struct ot *o)
{
	int k;

	for (k = 0; k < 2; k++) {
		double *z = (double *)&o->c[k];
		size_t i;

		/* every filter's state, and the envelope after them */
		for (i = 0; i <= offsetof(struct ot_chan, env) / sizeof(*z); i++)
			if (fabs(z[i]) < 1e-20)
				z[i] = 0;
	}
	if (o->mean2 < 1e-30)
		o->mean2 = 0;
}

#endif
