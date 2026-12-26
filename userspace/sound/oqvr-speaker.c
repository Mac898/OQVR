// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-speaker.so: the headset speaker's limiters and tuning (oqvr-speaker.h) as one library with two entries:
 *
 *   ladspa_descriptor           a LADSPA plugin, label oqvr_speaker (in, in, out, out, latency), for PipeWire's card
 *   oqvr_speaker_new, _s16, ...    for a program that plays to the card itself: S16 stereo in place
 *
 * The limiters work whenever the library is loaded. What it follows, looked at ten times a second by a thread of its
 * own, never by the sound's thread:
 *   the switch   /run/oqvr-speaker: `on` or `off`, then any of bass= harmonics= treble= level= and
 *                cuts=HZ/Q/DB,HZ/Q/DB,... (whole numbers; see struct ot_tuning; what is not there is 0). No such file, or
 *                any other first word: the tuning is off.
 *   the volume   the sound card Quest2's controls: the speaker's volume sets the limits. A read that fails keeps the
 *                last volume for HOLD_READS reads, then counts as full volume (the lowest limits), as does a card that
 *                never answered and a thread that gave nothing for STALE_S seconds of sound. Only with the speaker
 *                switched off and the headphones on does the sound pass unchanged.
 * It writes one line of what it does to a file of its own in /run/oqvr-speaker.d while it is loaded, for `oqvr-speaker
 * status`; nothing else. OQVR_TUNE_SWITCH, OQVR_TUNE_STATE and OQVR_TUNE_DEV name another switch file, another directory
 * for that line and another directory than /dev/snd.
 */
#define _GNU_SOURCE
#include "oqvr-speaker.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <sound/asound.h>

#define EXPORT __attribute__((visibility("default")))
#define CARD "Quest2"
#define HOLD_READS 3
#define STALE_S 0.5

/* What the thread found, handed over whole: the sound's thread takes it only when it need not wait. */
struct seen {
	int on, bypass;
	double volume;
	struct ot_tuning t;
};

struct tune {
	struct ot o;
	struct seen next, used;
	double idle;		/* frames of sound since the thread last gave something */
	int fresh, quit, started, lost;
	pthread_t thread;
	pthread_mutex_t lock;
	pthread_cond_t wake;
	float *port[5];
};

/* The thread's own: the card and what it last said. */
struct card {
	int fd, failed;		/* failed: reads in a row */
	int bypass;
	double volume;
};

/* HZ/Q/DB,HZ/Q/DB,... up to the first that is not one. */
static void read_cuts(const char *w, struct ot_cut *cut)
{
	int i, hz, q, db, n;

	for (i = 0; i < OT_CUTS && sscanf(w, "%d/%d/%d%n", &hz, &q, &db, &n) == 3; i++) {
		cut[i] = (struct ot_cut){ hz, q, db };
		w += n;
		if (*w++ != ',')
			return;
	}
}

/* The switch file; 0 = off. */
static int read_switch(const char *path, struct ot_tuning *t)
{
	char buf[256], *w, *save = NULL;
	int fd, on;
	ssize_t n;

	*t = (struct ot_tuning){ 0 };
	fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return 0;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return 0;
	buf[n] = 0;
	w = strtok_r(buf, " \t\n", &save);
	on = w && !strcmp(w, "on");
	while (on && (w = strtok_r(NULL, " \t\n", &save))) {
		int v;

		if (sscanf(w, "bass=%d", &v) == 1)
			t->bass = v;
		else if (sscanf(w, "harmonics=%d", &v) == 1)
			t->harmonics = v;
		else if (sscanf(w, "treble=%d", &v) == 1)
			t->treble = v;
		else if (sscanf(w, "level=%d", &v) == 1)
			t->level = v;
		else if (!strncmp(w, "cuts=", 5))
			read_cuts(w + 5, t->cut);
	}
	return on;
}

/* The control device of the card, or -1. */
static int open_card(const char *dir)
{
	int i;

	for (i = 0; i < 8; i++) {
		struct snd_ctl_card_info info = { 0 };
		char path[128];
		int fd;

		snprintf(path, sizeof(path), "%s/controlC%d", dir, i);
		fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
		if (fd < 0)
			continue;
		if (ioctl(fd, SNDRV_CTL_IOCTL_CARD_INFO, &info) == 0 && !strcmp((const char *)info.id, CARD))
			return fd;
		close(fd);
	}
	return -1;
}

/* A control's largest channel, or -1. */
static long control(int fd, const char *name, int channels)
{
	struct snd_ctl_elem_value v = { 0 };
	long a, b;

	v.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
	snprintf((char *)v.id.name, sizeof(v.id.name), "%s", name);
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &v) < 0)
		return -1;
	a = v.value.integer.value[0];
	b = channels > 1 ? v.value.integer.value[1] : a;
	return a > b ? a : b;
}

/* The speaker's volume and whether the headphones play instead. 0 if the card does not answer. */
static int read_card(struct card *c, const char *dir)
{
	long vol;

	if (c->fd < 0)
		c->fd = open_card(dir);
	if (c->fd < 0)
		return 0;
	vol = control(c->fd, "Speaker Playback Volume", 2);
	if (vol < 0) {
		close(c->fd);
		c->fd = -1;
		return 0;
	}
	c->volume = (vol - 87) * 0.75;	/* the control: 87 = 0 dB, 0.75 dB a step */
	c->bypass = control(c->fd, "Speaker Out Switch", 1) == 0 && control(c->fd, "Headphone Out Switch", 1) > 0;
	return 1;
}

static void look(struct seen *s, struct card *c, const char *file, const char *dir)
{
	s->on = read_switch(file, &s->t);
	if (read_card(c, dir)) {
		c->failed = 0;
	} else if (c->failed < HOLD_READS) {
		c->failed++;
	} else {
		c->volume = 0;
		c->bypass = 0;
	}
	s->volume = c->volume;
	s->bypass = c->bypass;
}

/* The line for `oqvr-speaker status`, whole or not at all; LAST: the line there now. */
static void tell(const char *file, const struct seen *s, const struct card *c, char *last, size_t n)
{
	char line[128], tmp[256];
	FILE *f;

	snprintf(line, sizeof(line), "limits=%s tuning=%s volume=%.2f card=%s\n", s->bypass ? "off(headphones)" : "on",
		 s->on && !s->bypass ? "on" : "off", s->volume, c->failed ? "silent" : "read");
	if (!strcmp(line, last))
		return;
	snprintf(last, n, "%s", line);
	snprintf(tmp, sizeof(tmp), "%s.new", file);
	f = fopen(tmp, "we");
	if (!f)
		return;
	fputs(line, f);
	if (fclose(f) != 0 || rename(tmp, file) != 0)
		unlink(tmp);
}

static const char *setting(const char *name, const char *def)
{
	const char *v = getenv(name);

	return v && *v ? v : def;
}

static struct timespec in_ms(long ms)
{
	struct timespec at;

	clock_gettime(CLOCK_MONOTONIC, &at);
	at.tv_nsec += ms * 1000000;
	at.tv_sec += at.tv_nsec / 1000000000;
	at.tv_nsec %= 1000000000;
	return at;
}

static void *watch(void *arg)
{
	const char *file = setting("OQVR_TUNE_SWITCH", "/run/oqvr-speaker"), *dir = setting("OQVR_TUNE_DEV", "/dev/snd");
	const char *state = setting("OQVR_TUNE_STATE", "/run/oqvr-speaker.d");
	static atomic_uint count;
	struct tune *t = arg;
	struct card c = { .fd = -1, .failed = HOLD_READS };
	char own[200], last[128] = "";

	mkdir(state, 0755);
	snprintf(own, sizeof(own), "%.150s/%d.%u", state, (int)getpid(), atomic_fetch_add(&count, 1));
	pthread_mutex_lock(&t->lock);
	while (!t->quit) {
		struct timespec at;
		struct seen s;

		pthread_mutex_unlock(&t->lock);
		look(&s, &c, file, dir);
		tell(own, &s, &c, last, sizeof(last));
		pthread_mutex_lock(&t->lock);
		t->next = s;
		t->fresh = 1;
		pthread_cond_signal(&t->wake);
		at = in_ms(100);
		while (!t->quit && pthread_cond_timedwait(&t->wake, &t->lock, &at) == 0)
			;
	}
	pthread_mutex_unlock(&t->lock);
	unlink(own);
	if (c.fd >= 0)
		close(c.fd);
	return NULL;
}

/* What the thread gave, or the lowest limits without the tuning when it gives nothing any more. */
static void use(struct tune *t, const struct seen *s)
{
	t->used = *s;
	ot_set(&t->o, s->on, s->t, s->volume);
	t->o.bypass = s->bypass;
}

static const struct seen nothing;

/* The thread, and its first look, so that the first sound has its limits. A card that does not answer in 0.3 s: the
 * lowest ones until it does. */
static void start(struct tune *t)
{
	struct timespec at = in_ms(300);

	if (t->started)
		return;
	use(t, &nothing);
	t->idle = 0;
	t->quit = t->fresh = 0;
	t->started = !t->lost && pthread_create(&t->thread, NULL, watch, t) == 0;
	if (!t->started)
		return;
	pthread_setname_np(t->thread, "oqvr-speaker");
	pthread_mutex_lock(&t->lock);
	while (!t->fresh && pthread_cond_timedwait(&t->wake, &t->lock, &at) == 0)
		;
	if (t->fresh)
		use(t, &t->next);
	t->fresh = 0;
	pthread_mutex_unlock(&t->lock);
}

/* A thread that hangs in the card's driver is left behind, with the memory and the code it comes back to. */
static void stop(struct tune *t)
{
	struct timespec at;
	Dl_info self;

	if (!t->started)
		return;
	pthread_mutex_lock(&t->lock);
	t->quit = 1;
	pthread_cond_signal(&t->wake);
	pthread_mutex_unlock(&t->lock);
	t->started = 0;
	clock_gettime(CLOCK_REALTIME, &at);
	at.tv_sec++;
	if (pthread_timedjoin_np(t->thread, NULL, &at) == 0)
		return;
	t->lost = 1;
	pthread_detach(t->thread);
	if (dladdr((void *)watch, &self))
		(void)!dlopen(self.dli_fname, RTLD_LAZY | RTLD_NODELETE);
}

static void take_settings(struct tune *t, size_t frames)
{
	if (pthread_mutex_trylock(&t->lock) == 0) {
		if (t->fresh) {
			t->fresh = 0;
			t->idle = 0;
			use(t, &t->next);
		}
		pthread_mutex_unlock(&t->lock);
	}
	t->idle += frames;
	if (t->idle > STALE_S * t->o.rate && (t->used.volume < 0 || t->used.bypass)) {
		struct seen s = t->used;

		s.volume = 0;
		s.bypass = 0;
		use(t, &s);
	}
}

EXPORT void *oqvr_speaker_new(unsigned rate)
{
	struct tune *t;
	pthread_condattr_t a;

	if (rate < 32000 || rate > 192000 || !(t = calloc(1, sizeof(*t))))
		return NULL;
	ot_init(&t->o, rate);
	pthread_mutex_init(&t->lock, NULL);
	pthread_condattr_init(&a);
	pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
	pthread_cond_init(&t->wake, &a);
	pthread_condattr_destroy(&a);
	start(t);
	ot_reset(&t->o);
	return t;
}

EXPORT void oqvr_speaker_free(void *p)
{
	struct tune *t = p;

	if (!t)
		return;
	stop(t);
	if (t->lost)
		return;
	pthread_cond_destroy(&t->wake);
	pthread_mutex_destroy(&t->lock);
	free(t);
}

/* The delay the library adds, in frames. */
EXPORT unsigned oqvr_speaker_delay(void)
{
	return OT_DELAY;
}

/* S16 stereo, in place. Returns 1 while the tuning is on; the limiters are there either way. */
EXPORT int oqvr_speaker_s16(void *p, int16_t *buf, size_t frames)
{
	struct tune *t = p;
	size_t i;

	take_settings(t, frames);
	for (i = 0; i < frames; i++, buf += 2) {
		float l = buf[0] / 32768.f, r = buf[1] / 32768.f;

		ot_frame(&t->o, &l, &r);
		buf[0] = (int16_t)lrintf(fminf(l * 32768.f, 32767.f));
		buf[1] = (int16_t)lrintf(fminf(r * 32768.f, 32767.f));
	}
	ot_settle(&t->o);
	return t->used.on && !t->used.bypass;
}

/* The part of LADSPA's interface (version 1.1) this plugin has, declared here: the values and the layout are the
 * interface's own. */
typedef void *handle;
struct range { int hint; float low, high; };
struct descriptor {
	unsigned long id;
	const char *label;
	int properties;
	const char *name, *maker, *copyright;
	unsigned long ports;
	const int *port_types;
	const char *const *port_names;
	const struct range *ranges;
	void *data;
	handle (*instantiate)(const struct descriptor *, unsigned long rate);
	void (*connect_port)(handle, unsigned long port, float *);
	void (*activate)(handle);
	void (*run)(handle, unsigned long frames);
	void (*run_adding)(handle, unsigned long frames);
	void (*set_gain)(handle, float);
	void (*deactivate)(handle);
	void (*cleanup)(handle);
};
enum { IN = 1, OUT = 2, CONTROL = 4, AUDIO = 8 };

static handle la_new(const struct descriptor *d, unsigned long rate)
{
	(void)d;
	return oqvr_speaker_new(rate <= 192000 ? rate : 0);
}

static void la_connect(handle h, unsigned long port, float *p)
{
	struct tune *t = h;

	if (port < 5)
		t->port[port] = p;
}

static void la_activate(handle h)
{
	struct tune *t = h;

	start(t);
	ot_reset(&t->o);
}

static void la_deactivate(handle h)
{
	stop(h);
}

static void la_run(handle h, unsigned long frames)
{
	struct tune *t = h;
	unsigned long i;

	if (t->port[4])
		*t->port[4] = OT_DELAY;
	if (!t->port[2] || !t->port[3])
		return;
	take_settings(t, frames);
	for (i = 0; i < frames; i++) {
		/* the outputs may be the inputs' own buffers */
		float l = t->port[0] ? t->port[0][i] : 0, r = t->port[1] ? t->port[1][i] : 0;

		ot_frame(&t->o, &l, &r);
		t->port[2][i] = l;
		t->port[3][i] = r;
	}
	ot_settle(&t->o);
}

static const int la_types[5] = { IN | AUDIO, IN | AUDIO, OUT | AUDIO, OUT | AUDIO, OUT | CONTROL };
static const char *const la_names[5] = { "In L", "In R", "Out L", "Out R", "latency" };
static const struct range la_ranges[5];
static const struct descriptor la = {
	.label = "oqvr_speaker", .name = "Headset speaker limiters and tuning", .maker = "Open Quest VR", .copyright = "GPL-3.0-or-later",
	.ports = 5, .port_types = la_types, .port_names = la_names, .ranges = la_ranges,
	.instantiate = la_new, .connect_port = la_connect, .activate = la_activate, .run = la_run,
	.deactivate = la_deactivate, .cleanup = oqvr_speaker_free,
};

EXPORT const struct descriptor *ladspa_descriptor(unsigned long i)
{
	return i == 0 ? &la : NULL;
}
