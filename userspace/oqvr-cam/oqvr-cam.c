// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-cam: capture frames from the Quest 2 tracking cameras (OV7251, external
 * trigger by the syncboss MCU) on a mainline kernel with qcom camss.
 *
 * Per camera N (bit N of the camera mask) the route is
 *   ov7251 -> msm_csiphyP -> msm_csidP -> msm_vfeP_rdi0 -> msm_vfeP_video0
 * with P from the camera -> CSIPHY map (default cam0..3 -> 0,1,2,3: MCU mask bit N
 * streams on CSIPHY N, observed with all four cameras), checked against the
 * sensor link in the media graph. The DT sensor nodes keep the
 * Android csiphy cells; oqvr-cam does not map by them.
 *
 * Order: media links and formats (no power), open syncboss_control0 and
 * syncboss0 (MCU out of reset), STREAMON on every video node (powers the
 * sensors), then the MCU commands init 0x2e -> trigger 0xa2 -> [sync 0xa4]
 * -> start 0x2c, all with the camera mask; capture (one line per frame: mean
 * without row 0, row 0's first values, the sensor's exposure lines from row
 * 0 and a hash); with --exposure/--gain, once every camera has delivered
 * FC_AFTER_FRAMES frames, one SET_DATA (type 0x03) item 0xa1 frame config
 * with four records (slot tags 1..4) for that mask, and per camera a summary
 * of the exposure lines before and after it; then always stop 0x2d,
 * STREAMOFF, links back, close. The tool writes only the six packet types in
 * oqvr_cam_proto.h to /dev/syncboss0.
 *
 * Exit: 0 every camera delivered frames, 1 usage, 2 streamed but at least
 * one camera delivered no frame, 3 setup failed, 4 frames OK but the
 * cleanup failed.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <linux/media.h>
#include <linux/media-bus-format.h>
#include <linux/v4l2-subdev.h>
#include <linux/videodev2.h>

#include "oqvr_cam_proto.h"

/* MEDIA_LNK_FL_LINK_TYPE is a signed shift in the uapi header */
#define Q2_LNK_TYPE	0xf0000000u

#define Q2CAM_VERSION "8"

#ifndef Q2_FAKE_SYS	/* a host build may supply its own versions of these calls */
#define q2_open open
#define q2_close close
#define q2_ioctl ioctl
#define q2_read read
#define q2_write write
#define q2_poll poll
#define q2_mmap mmap
#define q2_munmap munmap
#define q2_clock_gettime clock_gettime
#define q2_alarm alarm
#define q2_usleep usleep
#endif

#define FRAMES_DEFAULT	30
#define FRAMES_MAX	1000
#define TIMEOUT_DEFAULT	10	/* s, capture phase after start */
#define TIMEOUT_MAX	60
#define FPS_DEFAULT	30
#define BUFS_DEFAULT	4
#define BUFS_MAX	8
#define SETUP_ALARM_S	20	/* media setup + syncboss open (<= 5 s MCU wake) */
#define CLEANUP_ALARM_S	10
#define REPLY_MS_INIT	3000	/* MCU programs the sensors over its own I2C */
#define REPLY_MS	1000
#define WRITE_BUSY_MS	500	/* driver refuses while a command is pending */
#define SETTLE_MS_DEFAULT 20	/* STREAMON -> 0x2e: sensor supplies and MCLK settle */
#define SETTLE_MS_MIN	5
#define SETTLE_MS_MAX	500
/* the 0xa1 goes out once every camera has this many frames: after the MCU's
 * first schedule commit, which replaces slot tables written before it */
#define FC_AFTER_FRAMES	3

enum { EXIT_OK = 0, EXIT_USAGE = 1, EXIT_NOFRAMES = 2, EXIT_SETUP = 3,
       EXIT_CLEANUP = 4 };
enum { MCU_NONE = 0, MCU_START = 1, MCU_STOP = 2 };
enum { A3_NONE = 0, A3_BEFORE = 1, A3_AFTER = 2 };	/* 0xa3 vs the 0x2c */
#define SOF_MAX		16	/* --sof: raw records shown per type */
#define SOF_TYPES_MAX	12	/* --sof: types shown raw at most */
#define SOF_PKT_SHOW	48	/* --sof: packet bytes shown per record */

struct opts {
	uint32_t mask;
	int frames, timeout_s, fps, bufs;
	int a2, a4, a4_mode;
	int a3;		/* A3_*: the 0xa3 frame rate at --fps */
	int sof;	/* raw stream0 records shown per type (0 = no reader) */
	int fc, fc_exp_us, fc_gain;	/* 0xa1 after 0x2c, only on request */
	int dry_run, settle_ms;
	int setup_only;	/* links and formats only, left set up */
	int mcu;	/* MCU_NONE, MCU_START, MCU_STOP: commands only */
	uint32_t width, height, code;
	int phy_of_cam[Q2_NCAMS];
	const char *out, *media, *sb, *sbctl, *sbstream;
};

/* ---- --sof: what the MCU's own stream carries while the cameras run --- */

struct sofmon {
	int fd;
	uint8_t buf[16384];
	size_t have;
	uint64_t t0_ns;
	uint64_t records, bytes, bad, types[256];
	unsigned int shown[256], types_shown;
	uint64_t nsync[4];		/* header status 0, 1, 2, other */
	int64_t off_first, off_last;
	int have_off;
	/* the shutter types under the inferred layouts: 0xe0 {u8 mask,
	 * u64 us}, 0xfe {.., u32 mask at +1, u64 us at +6, u32 count at +14} */
	uint64_t sh_n[2], sh_last[2], sh_dt_min[2], sh_dt_max[2];
	uint32_t sh_masks[2];
};

/* ---- media topology ------------------------------------------------- */

struct topo {
	struct media_v2_entity *ent;
	struct media_v2_interface *intf;
	struct media_v2_pad *pad;
	struct media_v2_link *lnk;
	uint32_t ne, ni, np, nl;
};

struct link_ref {
	uint32_t src_ent, src_idx, sink_ent, sink_idx;
	uint32_t flags_before;	/* as found */
	int changed;
};

struct route {
	int cam, phy;
	uint32_t e_sensor, e_phy, e_csid, e_rdi, e_video;
	uint32_t sensor_pad;
	char n_sensor[64];
	char dev_sensor[64], dev_phy[64], dev_csid[64], dev_rdi[64],
	     dev_video[64];
	struct link_ref l_phy_csid, l_csid_rdi;
};

/* ---- per-camera capture state --------------------------------------- */

struct buf {
	void *p;
	size_t len;
};

struct cam {
	struct route r;
	int vfd;
	int streaming;
	struct buf b[BUFS_MAX];
	unsigned int nbufs;
	uint32_t code, width, height, bpl, sizeimage, pixfmt;
	int bits;
	/* results */
	unsigned int frames, dropped, short_bytes;
	uint32_t seq_first, seq_last;
	uint64_t ts_first_ns, ts_last_ns, dt_min_ns, dt_max_ns;
	double pix_sum;
	uint64_t pix_n;
	unsigned int pix_min, pix_max;
	uint64_t t0_ns;		/* 0x2c reply: frame times are relative */
	uint8_t *last;
	char first_path[PATH_MAX], last_path[PATH_MAX];
	int done;
	/* exposure lines (row 0) around the 0xa1: frames before it, the last
	 * one's lines as the baseline, one changed flag per frame after it */
	unsigned int fc_before, fc_after, fc_nchanged;
	int have_base, have_after;
	unsigned int base_lines, after_lines;
	uint8_t fc_chg[FRAMES_MAX];
};

static volatile sig_atomic_t g_stop;
static volatile sig_atomic_t g_alarm;
static volatile sig_atomic_t g_in_cleanup;

static void on_signal(int sig)
{
	if (sig == SIGALRM) {
		g_alarm = 1;
		if (g_in_cleanup) {
			static const char m[] =
				"oqvr-cam cleanup status=timeout\noqvr-cam result exit=4\n";
			ssize_t rc = write(1, m, sizeof(m) - 1);

			(void)rc;
			_exit(EXIT_CLEANUP);
		}
		return;
	}
	g_stop = sig;
}

static void install_signals(void)
{
	struct sigaction sa;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;	/* no SA_RESTART: poll/ioctl return EINTR */
	sigemptyset(&sa.sa_mask);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	sigaction(SIGALRM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
}

static int stop_requested(void)
{
	return g_stop || g_alarm;
}

static uint64_t now_ns(void)
{
	struct timespec ts;

	q2_clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void say(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	fflush(stdout);
}

static int xioctl(int fd, unsigned long req, void *arg)
{
	int rc;

	do {
		rc = q2_ioctl(fd, req, arg);
	} while (rc < 0 && errno == EINTR && !stop_requested());
	return rc;
}

/* ---- topology helpers (pure) ---------------------------------------- */

static const struct media_v2_entity *ent_by_name(const struct topo *t,
						 const char *name)
{
	uint32_t i;

	for (i = 0; i < t->ne; i++)
		if (!strncmp(t->ent[i].name, name, sizeof(t->ent[i].name)))
			return &t->ent[i];
	return NULL;
}

static const struct media_v2_entity *ent_by_id(const struct topo *t,
					       uint32_t id)
{
	uint32_t i;

	for (i = 0; i < t->ne; i++)
		if (t->ent[i].id == id)
			return &t->ent[i];
	return NULL;
}

static const struct media_v2_pad *pad_by_id(const struct topo *t, uint32_t id)
{
	uint32_t i;

	for (i = 0; i < t->np; i++)
		if (t->pad[i].id == id)
			return &t->pad[i];
	return NULL;
}

static const struct media_v2_pad *pad_of(const struct topo *t, uint32_t ent,
					 uint32_t index)
{
	uint32_t i;

	for (i = 0; i < t->np; i++)
		if (t->pad[i].entity_id == ent && t->pad[i].index == index)
			return &t->pad[i];
	return NULL;
}

/* Data link between two pads, or NULL */
static const struct media_v2_link *link_between(const struct topo *t,
						uint32_t src_pad,
						uint32_t sink_pad)
{
	uint32_t i;

	for (i = 0; i < t->nl; i++) {
		const struct media_v2_link *l = &t->lnk[i];

		if ((l->flags & Q2_LNK_TYPE) !=
		    MEDIA_LNK_FL_DATA_LINK)
			continue;
		if (l->source_id == src_pad && l->sink_id == sink_pad)
			return l;
	}
	return NULL;
}

/* The devnode interface of an entity: major/minor, or -1 */
static int ent_devnode(const struct topo *t, uint32_t ent, uint32_t *maj,
		       uint32_t *min)
{
	uint32_t i, j;

	for (i = 0; i < t->nl; i++) {
		const struct media_v2_link *l = &t->lnk[i];

		if ((l->flags & Q2_LNK_TYPE) !=
		    MEDIA_LNK_FL_INTERFACE_LINK || l->sink_id != ent)
			continue;
		for (j = 0; j < t->ni; j++) {
			if (t->intf[j].id != l->source_id)
				continue;
			*maj = t->intf[j].devnode.major;
			*min = t->intf[j].devnode.minor;
			return 0;
		}
	}
	return -1;
}

/*
 * Resolve the route for camera @cam on CSIPHY @phy. Returns 0, or -1 with
 * a reason in @why.
 */
static int route_resolve(const struct topo *t, int cam, int phy,
			 struct route *r, char *why, size_t whysz)
{
	const struct media_v2_entity *e_phy, *e_csid, *e_rdi, *e_vid, *e_sen;
	const struct media_v2_pad *p_phy_sink, *p_phy_src, *p_csid_sink,
		*p_csid_src, *p_rdi_sink, *p_rdi_src, *p_vid, *p;
	const struct media_v2_link *l;
	char name[64];
	uint32_t i;

	memset(r, 0, sizeof(*r));
	r->cam = cam;
	r->phy = phy;

	snprintf(name, sizeof(name), "msm_csiphy%d", phy);
	e_phy = ent_by_name(t, name);
	snprintf(name, sizeof(name), "msm_csid%d", phy);
	e_csid = ent_by_name(t, name);
	snprintf(name, sizeof(name), "msm_vfe%d_rdi0", phy);
	e_rdi = ent_by_name(t, name);
	snprintf(name, sizeof(name), "msm_vfe%d_video0", phy);
	e_vid = ent_by_name(t, name);
	if (!e_phy || !e_csid || !e_rdi || !e_vid) {
		snprintf(why, whysz, "no %s entity",
			 !e_phy ? "csiphy" : !e_csid ? "csid" :
			 !e_rdi ? "vfe rdi0" : "vfe video0");
		return -1;
	}
	p_phy_sink = pad_of(t, e_phy->id, 0);
	p_phy_src = pad_of(t, e_phy->id, 1);
	p_csid_sink = pad_of(t, e_csid->id, 0);
	p_csid_src = pad_of(t, e_csid->id, 1);
	p_rdi_sink = pad_of(t, e_rdi->id, 0);
	p_rdi_src = pad_of(t, e_rdi->id, 1);
	p_vid = pad_of(t, e_vid->id, 0);
	if (!p_phy_sink || !p_phy_src || !p_csid_sink || !p_csid_src ||
	    !p_rdi_sink || !p_rdi_src || !p_vid) {
		snprintf(why, whysz, "missing pad");
		return -1;
	}

	/* The sensor: the source of the enabled link into csiphy pad 0 */
	e_sen = NULL;
	for (i = 0; i < t->nl; i++) {
		l = &t->lnk[i];
		if ((l->flags & Q2_LNK_TYPE) !=
		    MEDIA_LNK_FL_DATA_LINK || l->sink_id != p_phy_sink->id ||
		    !(l->flags & MEDIA_LNK_FL_ENABLED))
			continue;
		p = pad_by_id(t, l->source_id);
		if (!p)
			continue;
		e_sen = ent_by_id(t, p->entity_id);
		r->sensor_pad = p->index;
		break;
	}
	if (!e_sen) {
		snprintf(why, whysz, "no sensor linked to csiphy%d", phy);
		return -1;
	}
	if (strncmp(e_sen->name, "ov7251", 6)) {
		snprintf(why, whysz, "csiphy%d source is '%.40s', not ov7251",
			 phy, e_sen->name);
		return -1;
	}

	if (!link_between(t, p_phy_src->id, p_csid_sink->id) ||
	    !link_between(t, p_csid_src->id, p_rdi_sink->id)) {
		snprintf(why, whysz, "no csiphy%d->csid%d->rdi0 links", phy,
			 phy);
		return -1;
	}
	l = link_between(t, p_rdi_src->id, p_vid->id);
	if (!l || !(l->flags & MEDIA_LNK_FL_ENABLED)) {
		snprintf(why, whysz, "vfe%d rdi0 -> video0 not enabled", phy);
		return -1;
	}

	r->e_sensor = e_sen->id;
	r->e_phy = e_phy->id;
	r->e_csid = e_csid->id;
	r->e_rdi = e_rdi->id;
	r->e_video = e_vid->id;
	snprintf(r->n_sensor, sizeof(r->n_sensor), "%.63s", e_sen->name);

	l = link_between(t, p_phy_src->id, p_csid_sink->id);
	r->l_phy_csid = (struct link_ref){ e_phy->id, 1, e_csid->id, 0,
					   l->flags, 0 };
	l = link_between(t, p_csid_src->id, p_rdi_sink->id);
	r->l_csid_rdi = (struct link_ref){ e_csid->id, 1, e_rdi->id, 0,
					   l->flags, 0 };
	return 0;
}

/* ---- media device --------------------------------------------------- */

static void topo_free(struct topo *t)
{
	free(t->ent);
	free(t->intf);
	free(t->pad);
	free(t->lnk);
	memset(t, 0, sizeof(*t));
}

static int topo_get(int mfd, struct topo *t)
{
	struct media_v2_topology q;
	int tries;

	for (tries = 0; tries < 3; tries++) {
		uint64_t ver;

		memset(&q, 0, sizeof(q));
		if (xioctl(mfd, MEDIA_IOC_G_TOPOLOGY, &q) < 0)
			return -1;
		ver = q.topology_version;
		topo_free(t);
		t->ne = q.num_entities;
		t->ni = q.num_interfaces;
		t->np = q.num_pads;
		t->nl = q.num_links;
		t->ent = calloc(t->ne + 1, sizeof(*t->ent));
		t->intf = calloc(t->ni + 1, sizeof(*t->intf));
		t->pad = calloc(t->np + 1, sizeof(*t->pad));
		t->lnk = calloc(t->nl + 1, sizeof(*t->lnk));
		if (!t->ent || !t->intf || !t->pad || !t->lnk) {
			errno = ENOMEM;
			return -1;
		}
		q.ptr_entities = (uintptr_t)t->ent;
		q.ptr_interfaces = (uintptr_t)t->intf;
		q.ptr_pads = (uintptr_t)t->pad;
		q.ptr_links = (uintptr_t)t->lnk;
		if (xioctl(mfd, MEDIA_IOC_G_TOPOLOGY, &q) < 0)
			return -1;
		if (q.topology_version == ver) {
			t->ne = q.num_entities;
			t->ni = q.num_interfaces;
			t->np = q.num_pads;
			t->nl = q.num_links;
			return 0;
		}
	}
	errno = EAGAIN;
	return -1;
}

/* /dev path of a char device, from /sys/dev/char/M:m/uevent DEVNAME= */
static int devpath(uint32_t maj, uint32_t min, char *out, size_t outsz)
{
	char p[96], buf[512], *s, *e;
	ssize_t n;
	int fd;

	snprintf(p, sizeof(p), "/sys/dev/char/%u:%u/uevent", maj, min);
	fd = q2_open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	n = q2_read(fd, buf, sizeof(buf) - 1);
	q2_close(fd);
	if (n <= 0)
		return -1;
	buf[n] = 0;
	s = strstr(buf, "DEVNAME=");
	if (!s)
		return -1;
	s += 8;
	e = strchr(s, '\n');
	if (e)
		*e = 0;
	snprintf(out, outsz, "/dev/%s", s);
	return 0;
}

static int route_devnodes(const struct topo *t, struct route *r, char *why,
			  size_t whysz)
{
	struct { uint32_t ent; char *dst; const char *what; } m[] = {
		{ r->e_sensor, r->dev_sensor, "sensor" },
		{ r->e_phy, r->dev_phy, "csiphy" },
		{ r->e_csid, r->dev_csid, "csid" },
		{ r->e_rdi, r->dev_rdi, "rdi" },
		{ r->e_video, r->dev_video, "video" },
	};
	unsigned int i;

	for (i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
		uint32_t maj, min;

		if (ent_devnode(t, m[i].ent, &maj, &min) ||
		    devpath(maj, min, m[i].dst, 64)) {
			snprintf(why, whysz, "no device node for the %s",
				 m[i].what);
			return -1;
		}
	}
	return 0;
}

static int link_set(int mfd, struct link_ref *l, int enable)
{
	struct media_link_desc d;

	memset(&d, 0, sizeof(d));
	d.source.entity = l->src_ent;
	d.source.index = l->src_idx;
	d.source.flags = MEDIA_PAD_FL_SOURCE;
	d.sink.entity = l->sink_ent;
	d.sink.index = l->sink_idx;
	d.sink.flags = MEDIA_PAD_FL_SINK;
	d.flags = enable ? MEDIA_LNK_FL_ENABLED : 0;
	return xioctl(mfd, MEDIA_IOC_SETUP_LINK, &d);
}

/*
 * Disable every other enabled data link into @sink_ent pad 0 (left by an
 * earlier run), so the csid and the rdi each have exactly one source.
 */
static int links_clear_into(int mfd, const struct topo *t, uint32_t sink_ent,
			    uint32_t keep_src_ent)
{
	const struct media_v2_pad *sink = pad_of(t, sink_ent, 0);
	uint32_t i;

	if (!sink)
		return -1;
	for (i = 0; i < t->nl; i++) {
		const struct media_v2_link *l = &t->lnk[i];
		const struct media_v2_pad *src;
		struct link_ref lr;

		if ((l->flags & Q2_LNK_TYPE) !=
		    MEDIA_LNK_FL_DATA_LINK || l->sink_id != sink->id ||
		    !(l->flags & MEDIA_LNK_FL_ENABLED) ||
		    (l->flags & MEDIA_LNK_FL_IMMUTABLE))
			continue;
		src = pad_by_id(t, l->source_id);
		if (!src || src->entity_id == keep_src_ent)
			continue;
		lr = (struct link_ref){ src->entity_id, src->index, sink_ent,
					0, l->flags, 0 };
		if (link_set(mfd, &lr, 0) < 0)
			return -1;
		say("oqvr-cam link cleared %s:%u -> %s:0\n",
		    ent_by_id(t, src->entity_id)->name, src->index,
		    ent_by_id(t, sink_ent)->name);
	}
	return 0;
}

/* ---- subdev / video formats ----------------------------------------- */

static const char *code_name(uint32_t code)
{
	switch (code) {
	case MEDIA_BUS_FMT_Y8_1X8:	return "Y8";
	case MEDIA_BUS_FMT_Y10_1X10:	return "Y10";
	default:			return "other";
	}
}

static uint32_t code_pixfmt(uint32_t code, int *bits)
{
	switch (code) {
	case MEDIA_BUS_FMT_Y8_1X8:
		*bits = 8;
		return V4L2_PIX_FMT_GREY;
	case MEDIA_BUS_FMT_Y10_1X10:
		*bits = 10;
		return V4L2_PIX_FMT_Y10P;
	default:
		*bits = 0;
		return 0;
	}
}

static int sd_fmt(const char *dev, uint32_t pad, int set,
		  struct v4l2_mbus_framefmt *f)
{
	struct v4l2_subdev_format sf;
	int fd, rc;

	fd = q2_open(dev, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return -1;
	memset(&sf, 0, sizeof(sf));
	sf.which = V4L2_SUBDEV_FORMAT_ACTIVE;
	sf.pad = pad;
	if (set)
		sf.format = *f;
	rc = xioctl(fd, set ? VIDIOC_SUBDEV_S_FMT : VIDIOC_SUBDEV_G_FMT, &sf);
	if (!rc)
		*f = sf.format;
	q2_close(fd);
	return rc;
}

static int fmt_same(const struct v4l2_mbus_framefmt *a,
		    const struct v4l2_mbus_framefmt *b)
{
	return a->code == b->code && a->width == b->width &&
	       a->height == b->height;
}

/* Set @f on each subdev along the route, following what the sensor gives. */
static int formats_set(struct cam *c, const struct opts *o, char *why,
		       size_t whysz)
{
	struct v4l2_mbus_framefmt want, f;
	struct { const char *dev; uint32_t sink, src; const char *what; } hop[] = {
		{ c->r.dev_phy, 0, 1, "csiphy" },
		{ c->r.dev_csid, 0, 1, "csid" },
		{ c->r.dev_rdi, 0, 1, "rdi" },
	};
	unsigned int i;

	memset(&want, 0, sizeof(want));
	want.code = o->code;
	want.width = o->width;
	want.height = o->height;
	want.field = V4L2_FIELD_NONE;
	want.colorspace = V4L2_COLORSPACE_RAW;

	f = want;
	if (sd_fmt(c->r.dev_sensor, c->r.sensor_pad, 1, &f) < 0) {
		f = want;
		if (sd_fmt(c->r.dev_sensor, c->r.sensor_pad, 0, &f) < 0) {
			snprintf(why, whysz, "sensor format: %s",
				 strerror(errno));
			return -1;
		}
	}
	if (!fmt_same(&f, &want))
		say("oqvr-cam cam=%d note: sensor gives %s %ux%u (asked %s %ux%u)\n",
		    c->r.cam, code_name(f.code), f.width, f.height,
		    code_name(want.code), want.width, want.height);
	want = f;

	for (i = 0; i < sizeof(hop) / sizeof(hop[0]); i++) {
		f = want;
		if (sd_fmt(hop[i].dev, hop[i].sink, 1, &f) < 0) {
			snprintf(why, whysz, "%s sink format: %s", hop[i].what,
				 strerror(errno));
			return -1;
		}
		if (i == 1) {	/* csid source pad: set explicitly as well */
			f = want;
			if (sd_fmt(hop[i].dev, hop[i].src, 1, &f) < 0) {
				snprintf(why, whysz, "csid source format: %s",
					 strerror(errno));
				return -1;
			}
		}
		f = want;
		if (sd_fmt(hop[i].dev, hop[i].src, 0, &f) < 0 ||
		    !fmt_same(&f, &want)) {
			snprintf(why, whysz, "%s source format is %s %ux%u",
				 hop[i].what, code_name(f.code), f.width,
				 f.height);
			return -1;
		}
	}
	c->code = want.code;
	c->width = want.width;
	c->height = want.height;
	c->pixfmt = code_pixfmt(c->code, &c->bits);
	if (!c->pixfmt) {
		snprintf(why, whysz, "unsupported bus code 0x%x", c->code);
		return -1;
	}
	return 0;
}

static int video_setup(struct cam *c, const struct opts *o, char *why,
		       size_t whysz)
{
	struct v4l2_capability cap;
	struct v4l2_format vf;
	struct v4l2_requestbuffers rb;
	unsigned int i;

	c->vfd = q2_open(c->r.dev_video, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (c->vfd < 0) {
		snprintf(why, whysz, "open %s: %s", c->r.dev_video,
			 strerror(errno));
		return -1;
	}
	memset(&cap, 0, sizeof(cap));
	if (xioctl(c->vfd, VIDIOC_QUERYCAP, &cap) < 0 ||
	    !(cap.device_caps & V4L2_CAP_VIDEO_CAPTURE_MPLANE) ||
	    !(cap.device_caps & V4L2_CAP_STREAMING)) {
		snprintf(why, whysz, "%s: not an mplane streaming capture node",
			 c->r.dev_video);
		return -1;
	}
	memset(&vf, 0, sizeof(vf));
	vf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	vf.fmt.pix_mp.width = c->width;
	vf.fmt.pix_mp.height = c->height;
	vf.fmt.pix_mp.pixelformat = c->pixfmt;
	vf.fmt.pix_mp.field = V4L2_FIELD_NONE;
	vf.fmt.pix_mp.num_planes = 1;
	if (xioctl(c->vfd, VIDIOC_S_FMT, &vf) < 0) {
		snprintf(why, whysz, "video S_FMT: %s", strerror(errno));
		return -1;
	}
	if (vf.fmt.pix_mp.pixelformat != c->pixfmt ||
	    vf.fmt.pix_mp.width != c->width ||
	    vf.fmt.pix_mp.height != c->height ||
	    vf.fmt.pix_mp.num_planes != 1) {
		snprintf(why, whysz, "video format adjusted to %ux%u planes=%u",
			 vf.fmt.pix_mp.width, vf.fmt.pix_mp.height,
			 vf.fmt.pix_mp.num_planes);
		return -1;
	}
	c->bpl = vf.fmt.pix_mp.plane_fmt[0].bytesperline;
	c->sizeimage = vf.fmt.pix_mp.plane_fmt[0].sizeimage;
	if (c->bpl < (c->bits == 8 ? c->width : c->width * 5 / 4) ||
	    c->sizeimage < c->bpl * c->height) {
		snprintf(why, whysz, "bad stride %u / size %u", c->bpl,
			 c->sizeimage);
		return -1;
	}

	memset(&rb, 0, sizeof(rb));
	rb.count = o->bufs;
	rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	rb.memory = V4L2_MEMORY_MMAP;
	if (xioctl(c->vfd, VIDIOC_REQBUFS, &rb) < 0 || rb.count < 2) {
		snprintf(why, whysz, "REQBUFS: %s (%u)", strerror(errno),
			 rb.count);
		return -1;
	}
	c->nbufs = rb.count > BUFS_MAX ? BUFS_MAX : rb.count;
	for (i = 0; i < c->nbufs; i++) {
		struct v4l2_plane pl;
		struct v4l2_buffer b;

		memset(&b, 0, sizeof(b));
		memset(&pl, 0, sizeof(pl));
		b.type = rb.type;
		b.memory = V4L2_MEMORY_MMAP;
		b.index = i;
		b.m.planes = &pl;
		b.length = 1;
		if (xioctl(c->vfd, VIDIOC_QUERYBUF, &b) < 0) {
			snprintf(why, whysz, "QUERYBUF: %s", strerror(errno));
			return -1;
		}
		c->b[i].len = pl.length;
		c->b[i].p = q2_mmap(NULL, pl.length, PROT_READ | PROT_WRITE,
				    MAP_SHARED, c->vfd, pl.m.mem_offset);
		if (c->b[i].p == MAP_FAILED) {
			c->b[i].p = NULL;
			snprintf(why, whysz, "mmap: %s", strerror(errno));
			return -1;
		}
		if (xioctl(c->vfd, VIDIOC_QBUF, &b) < 0) {
			snprintf(why, whysz, "QBUF: %s", strerror(errno));
			return -1;
		}
	}
	c->last = calloc(1, c->sizeimage);
	if (!c->last) {
		snprintf(why, whysz, "out of memory");
		return -1;
	}
	return 0;
}

/* ---- frame statistics and PGM --------------------------------------- */

static unsigned int px(const struct cam *c, const uint8_t *img,
		       unsigned int x, unsigned int y)
{
	const uint8_t *line = img + (size_t)y * c->bpl;

	return c->bits == 8 ? line[x] : q2_y10p_pixel(line, x);
}

static void frame_stats(struct cam *c, const uint8_t *img)
{
	unsigned int x, y, v;

	for (y = 0; y < c->height; y++)
		for (x = 0; x < c->width; x++) {
			v = px(c, img, x, y);
			c->pix_sum += v;
			if (v < c->pix_min)
				c->pix_min = v;
			if (v > c->pix_max)
				c->pix_max = v;
		}
	c->pix_n += (uint64_t)c->width * c->height;
}

/*
 * One line per frame: the mean of rows 1.. (row 0 is the sensor's embedded
 * line), row 0's first 8 values, the exposure in lines from row 0 values 6
 * and 7 (and in us, about 19 us a line) and an FNV-1a hash of all of row 0.
 * The hash changes on every frame (other row-0 values vary); the exposure
 * lines are the signal for a frame-config change. Returns the lines.
 */
#define ROW0_SHOW 8
static unsigned int frame_line(const struct cam *c, const uint8_t *img,
			       uint32_t seq, uint64_t ts)
{
	char r0[ROW0_SHOW * 6 + 1];
	size_t o = 0;
	double sum = 0;
	uint32_t h = Q2_FNV1A_INIT;
	unsigned int x, y, v, lines = 0;
	uint64_t n = 0;

	r0[0] = 0;
	for (x = 0; x < c->width; x++) {
		v = px(c, img, x, 0);
		h = q2_fnv1a(h, v);
		if (x < ROW0_SHOW)
			o += snprintf(r0 + o, sizeof(r0) - o, "%s%u",
				      x ? "," : "", v);
	}
	if (c->width > Q2_ROW0_EXP_LO)
		lines = q2_row0_lines(px(c, img, Q2_ROW0_EXP_HI, 0),
				      px(c, img, Q2_ROW0_EXP_LO, 0), c->bits);
	for (y = 1; y < c->height; y++)
		for (x = 0; x < c->width; x++) {
			sum += px(c, img, x, y);
			n++;
		}
	say("oqvr-cam frame cam=%d n=%u seq=%u t_ms=%.1f mean=%.2f row0=%s "
	    "lines=%u exp_us=%u row0_fnv=%08x\n", c->r.cam, c->frames, seq,
	    ((double)ts - (double)c->t0_ns) / 1e6, n ? sum / (double)n : 0.0,
	    r0, lines, lines * Q2_LINE_US, h);
	return lines;
}

/* After the 0xa1 (@fc_ns, 0 = not sent): which side of it a frame is on and
 * whether its exposure lines differ from the last frame before it. */
static void fc_track(struct cam *c, uint64_t ts, uint64_t fc_ns,
		     unsigned int lines)
{
	int chg;

	if (!fc_ns || ts < fc_ns) {
		c->fc_before++;
		c->have_base = 1;
		c->base_lines = lines;
		return;
	}
	chg = c->have_base && lines != c->base_lines;
	if (c->fc_after < FRAMES_MAX)
		c->fc_chg[c->fc_after] = (uint8_t)chg;
	c->fc_after++;
	c->fc_nchanged += chg;
	if (chg || !c->fc_nchanged)	/* the changed value once there is one */
		c->after_lines = lines;
	c->have_after = 1;
}

static void fc_report(const struct cam *c)
{
	char b[16] = "-", a[16] = "-";

	if (c->have_base)
		snprintf(b, sizeof(b), "%u", c->base_lines);
	if (c->have_after)
		snprintf(a, sizeof(a), "%u", c->after_lines);
	say("oqvr-cam fc cam=%d before=%u after=%u lines_before=%s lines_after=%s "
	    "changed=%u/%u pattern=%s\n", c->r.cam, c->fc_before, c->fc_after,
	    b, a, c->fc_nchanged, c->fc_after,
	    q2_fc_pattern_name(q2_fc_pattern(c->fc_chg,
			c->fc_after < FRAMES_MAX ? c->fc_after : FRAMES_MAX)));
}

static int write_pgm(const struct cam *c, const uint8_t *img, const char *path)
{
	unsigned int x, y, v;
	FILE *f = fopen(path, "wb");
	int ok;

	if (!f)
		return -1;
	fprintf(f, "P5\n%u %u\n%u\n", c->width, c->height,
		c->bits == 8 ? 255 : 1023);
	for (y = 0; y < c->height; y++)
		for (x = 0; x < c->width; x++) {
			v = px(c, img, x, y);
			if (c->bits == 8) {
				fputc((int)v, f);
			} else {
				fputc((int)(v >> 8), f);
				fputc((int)(v & 0xff), f);
			}
		}
	ok = !ferror(f);
	return (fclose(f) == 0 && ok) ? 0 : -1;
}

/* ---- syncboss ------------------------------------------------------- */

struct sb {
	int fd, cfd;
	int cmds_sent;	/* a camera command reached the driver */
};

static void sb_drain(struct sb *s)
{
	uint8_t rec[512];
	struct pollfd p = { .fd = s->cfd, .events = POLLIN };

	while (q2_poll(&p, 1, 0) > 0 && (p.revents & POLLIN))
		if (q2_read(s->cfd, rec, sizeof(rec)) <= 0)
			break;
}

/*
 * Write one packet and wait for its 0x7d reply. Returns 0 with @status
 * filled, -1 if the driver refused or failed the write (errno), -2 on reply
 * timeout.
 */
static int sb_cmd(struct sb *s, const uint8_t *pkt, int len, int reply_ms,
		  uint32_t *status, unsigned int *ms)
{
	uint64_t t0 = now_ns(), deadline;
	ssize_t n;

	sb_drain(s);
	for (;;) {
		n = q2_write(s->fd, pkt, (size_t)len);
		if (n == len)
			break;
		if (n >= 0) {
			errno = EIO;
			return -1;
		}
		if (errno != EBUSY && errno != EINTR)
			return -1;
		if (now_ns() - t0 > WRITE_BUSY_MS * 1000000ull)
			return -1;
		q2_usleep(5000);
	}
	s->cmds_sent = 1;

	deadline = now_ns() + (uint64_t)reply_ms * 1000000ull;
	for (;;) {
		struct pollfd p = { .fd = s->cfd, .events = POLLIN };
		uint64_t now = now_ns();
		uint8_t rec[512], seq;
		int left, rc;

		if (now >= deadline) {
			*ms = (unsigned int)((now - t0) / 1000000);
			return -2;
		}
		left = (int)((deadline - now) / 1000000) + 1;
		rc = q2_poll(&p, 1, left > 100 ? 100 : left);
		if (rc <= 0)
			continue;
		n = q2_read(s->cfd, rec, sizeof(rec));
		if (n <= 0)
			continue;
		if (q2_parse_reply(rec, (size_t)n, &seq, status) == 1 &&
		    seq == pkt[1]) {
			*ms = (unsigned int)((now_ns() - t0) / 1000000);
			return 0;
		}
	}
}

static void hexs(const uint8_t *p, int n, char *out, size_t outsz)
{
	size_t o = 0;
	int i;

	out[0] = 0;
	for (i = 0; i < n && o + 3 < outsz; i++)
		o += snprintf(out + o, outsz - o, "%02x", p[i]);
}

/*
 * Send @pkt and print one record line. Returns 0 if the MCU answered with
 * status 0, 1 if it answered with another status, -1 refused/failed write,
 * -2 no reply.
 */
static int sb_send(struct sb *s, const uint8_t *pkt, int len, uint32_t mask,
		   int reply_ms)
{
	uint32_t status = 0;
	unsigned int ms = 0;
	char hex[2 * Q2_PKT_MAX + 1];
	int rc;

	hexs(pkt, len, hex, sizeof(hex));
	rc = sb_cmd(s, pkt, len, reply_ms, &status, &ms);
	if (rc == -1)
		say("oqvr-cam sb op=0x%02x name=%s mask=0x%x seq=0x%02x len=%d "
		    "write=refused errno=%d (%s) pkt=%s\n", pkt[0],
		    q2_pkt_name(pkt), mask, pkt[1], len, errno,
		    strerror(errno), hex);
	else if (rc == -2)
		say("oqvr-cam sb op=0x%02x name=%s mask=0x%x seq=0x%02x len=%d "
		    "write=ok reply=none ms=%u pkt=%s\n", pkt[0],
		    q2_pkt_name(pkt), mask, pkt[1], len, ms, hex);
	else
		say("oqvr-cam sb op=0x%02x name=%s mask=0x%x seq=0x%02x len=%d "
		    "write=ok reply=0x%x ms=%u%s\n", pkt[0], q2_pkt_name(pkt),
		    mask, pkt[1], len, status, ms,
		    status == Q2_STATUS_UNSUPPORTED ? " (unsupported)" : "");
	if (rc < 0)
		return rc;
	return status ? 1 : 0;
}

/*
 * --a3: the SET_DATA 0xa3 frame rate, one entry {mask, 1e6 / fps us}. It
 * must reach the MCU and answer status 0: 0 if so, else -1 (the caller
 * then stops the cameras).
 */
static int a3_send(struct sb *s, const struct opts *o, uint32_t mask,
		   const char *when)
{
	uint8_t pkt[Q2_PKT_MAX];
	uint64_t per = q2_period_us((unsigned int)o->fps);
	int n, rc;

	n = q2_pkt_frame_rate(pkt, sizeof(pkt), mask, per);
	if (n < 0) {
		say("oqvr-cam a3 mask=0x%x period_us=%llu when=%s result=encode-refused\n",
		    mask, (unsigned long long)per, when);
		return -1;
	}
	rc = sb_send(s, pkt, n, mask, REPLY_MS);
	say("oqvr-cam a3 mask=0x%x period_us=%llu fps=%d when=%s result=%s\n",
	    mask, (unsigned long long)per, o->fps, when,
	    rc == 0 ? "ok" : rc == 1 ? "status" : rc == -1 ? "refused" :
	    "noreply");
	return rc == 0 ? 0 : -1;
}

/* ---- --sof: the stream0 reader (read only; it sends nothing) --------- */

static void sof_open(struct sofmon *m, const struct opts *o)
{
	memset(m, 0, sizeof(*m));
	m->fd = -1;
	if (!o->sof)
		return;
	m->fd = q2_open(o->sbstream, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	m->t0_ns = now_ns();
	if (m->fd < 0)
		say("oqvr-cam sof open %s failed: %s (no stream records)\n",
		    o->sbstream, strerror(errno));
	else
		say("oqvr-cam sof open %s ok show=%d\n", o->sbstream, o->sof);
}

static void sof_shutter(struct sofmon *m, int k, uint32_t mask, uint64_t us)
{
	if (m->sh_n[k]) {
		uint64_t dt = us > m->sh_last[k] ? us - m->sh_last[k] : 0;

		if (m->sh_n[k] == 1 || dt < m->sh_dt_min[k])
			m->sh_dt_min[k] = dt;
		if (dt > m->sh_dt_max[k])
			m->sh_dt_max[k] = dt;
	}
	m->sh_n[k]++;
	m->sh_last[k] = us;
	m->sh_masks[k] |= mask;
}

static void sof_record(struct sofmon *m, const struct opts *o,
		       const uint8_t *rec, size_t hlen)
{
	const uint8_t *pkt = rec + hlen;
	unsigned int t = pkt[0], plen = pkt[2], want;
	int st = rec[3] <= 2 ? rec[3] : 3;

	m->records++;
	m->types[t]++;
	m->nsync[st]++;
	if (st == 1) {
		int64_t off = (int64_t)q2_get_le64(rec + 4);

		if (!m->have_off)
			m->off_first = off;
		m->off_last = off;
		m->have_off = 1;
	}
	if (t == 0xe0 && plen >= 9)
		sof_shutter(m, 0, pkt[3], q2_get_le64(pkt + 4));
	if (t == 0xfe && plen >= 0x12)
		sof_shutter(m, 1, q2_get_le32(pkt + 4), q2_get_le64(pkt + 9));
	/* raw: the first N of each type (IMU 0x50: 2, for its header) */
	want = t == 0x50 ? (o->sof < 2 ? (unsigned int)o->sof : 2) :
			   (unsigned int)o->sof;
	if (m->shown[t] < want &&
	    (m->shown[t] || m->types_shown < SOF_TYPES_MAX)) {
		char hh[2 * 64 + 2], ph[2 * SOF_PKT_SHOW + 2];
		unsigned int show = 3 + plen;

		if (!m->shown[t])
			m->types_shown++;
		m->shown[t]++;
		if (show > SOF_PKT_SHOW)
			show = SOF_PKT_SHOW;
		hexs(rec, (int)hlen, hh, sizeof(hh));
		hexs(pkt, (int)show, ph, sizeof(ph));
		say("oqvr-cam sof rec type=0x%02x n=%u t_ms=%.1f len=%u hdr=%s pkt=%s%s\n",
		    t, m->shown[t], (double)(now_ns() - m->t0_ns) / 1e6, plen,
		    hh, ph, show < 3 + plen ? " ..." : "");
	}
}

/* read what is there now; parse whole records, keep a partial one */
static void sof_poll(struct sofmon *m, const struct opts *o)
{
	for (;;) {
		ssize_t n;
		size_t off = 0, hlen;
		int r;

		if (m->fd < 0 || m->have >= sizeof(m->buf))
			return;
		n = q2_read(m->fd, m->buf + m->have, sizeof(m->buf) - m->have);
		if (n <= 0)
			return;
		m->bytes += (uint64_t)n;
		m->have += (size_t)n;
		while ((r = q2_rec_split(m->buf + off, m->have - off, &hlen)) > 0) {
			sof_record(m, o, m->buf + off, hlen);
			off += (size_t)r;
		}
		if (r < 0) {	/* lost the record boundary: drop the rest */
			m->bad++;
			off = m->have;
		}
		memmove(m->buf, m->buf + off, m->have - off);
		m->have -= off;
	}
}

static void sof_report(struct sofmon *m, const struct opts *o)
{
	char line[256 * 16];
	size_t lo = 0;
	int t, k;

	if (!o->sof)
		return;
	if (m->fd >= 0) {
		sof_poll(m, o);
		q2_close(m->fd);
		m->fd = -1;
	}
	line[0] = 0;
	for (t = 0; t < 256 && lo + 24 < sizeof(line); t++)
		if (m->types[t])
			lo += (size_t)snprintf(line + lo, sizeof(line) - lo,
					       " 0x%02x:%llu", t,
					       (unsigned long long)m->types[t]);
	say("oqvr-cam stream records=%llu bytes=%llu bad=%llu types%s\n",
	    (unsigned long long)m->records, (unsigned long long)m->bytes,
	    (unsigned long long)m->bad, lo ? line : " none");
	say("oqvr-cam stream offset-status invalid=%llu valid=%llu error=%llu other=%llu offset_us first=%lld last=%lld\n",
	    (unsigned long long)m->nsync[0], (unsigned long long)m->nsync[1],
	    (unsigned long long)m->nsync[2], (unsigned long long)m->nsync[3],
	    m->have_off ? (long long)m->off_first : 0LL,
	    m->have_off ? (long long)m->off_last : 0LL);
	for (k = 0; k < 2; k++)
		say("oqvr-cam sof type=0x%s n=%llu masks=0x%x mcu_dt_us min=%llu max=%llu (layout inferred)\n",
		    k ? "fe" : "e0", (unsigned long long)m->sh_n[k],
		    m->sh_masks[k], (unsigned long long)m->sh_dt_min[k],
		    (unsigned long long)m->sh_dt_max[k]);
}

/* ---- usage and options ---------------------------------------------- */

static void usage(FILE *f)
{
	fprintf(f,
"usage: oqvr-cam [options]\n"
"  --cams LIST      cameras by id, e.g. 0,1,2,3 or all (default all)\n"
"  --frames N       frames per camera, 1..%d (default %d)\n"
"  --timeout S      capture time limit after start, 1..%d s (default %d)\n"
"  --fps HZ         trigger rate for 0xa2, 1..60 (default %d)\n"
"  --no-a2          do not send the 0xa2 trigger config\n"
"  --a3 before|after  send the SET_DATA 0xa3 frame rate (--fps 30..60, one\n"
"                   entry for the camera mask) after 0x2e and before or\n"
"                   after 0x2c; it must answer status 0; no 0xa2 with it\n"
"  --sof N          capture: read /dev/syncboss_stream0 (read only) and print\n"
"                   the first N raw records of each packet type (1..%d),\n"
"                   the type counts and the time-offset header states\n"
"  --sbstream DEV   syncboss stream reader (default /dev/syncboss_stream0)\n"
"  --a4 MODE        also send the 0xa4 sync config, MODE 0..255 (default off)\n"
"  --exposure US    with --gain: one SET_DATA 0xa1 frame config (slot tags\n"
"                   1..4) once every camera has %d frames, %d..%d us\n"
"                   (default: none sent)\n"
"  --gain G         with --exposure: sensor gain %d..%d\n"
"  --out DIR        write camN-first.pgm and camN-last.pgm into DIR\n"
"  --size WxH       requested sensor size (default 640x481)\n"
"  --fmt Y8|Y10     requested sensor bus format (default Y10; Y8 gets no frames)\n"
"  --map P0,P1,P2,P3  CSIPHY of cam0..cam3 (default 0,1,2,3)\n"
"  --buffers N      V4L2 buffers per camera, 2..%d (default %d)\n"
"  --settle-ms MS   wait after STREAMON before 0x2e, %d..%d (default %d)\n"
"  --media DEV      media device (default /dev/media0)\n"
"  --sb DEV         syncboss device (default /dev/syncboss0)\n"
"  --sbctl DEV      syncboss control reader (default /dev/syncboss_control0)\n"
"  --dry-run        resolve and print the routes; change nothing\n"
"  --setup-only     links and formats only, left set up for another\n"
"                   program; prints the video nodes; no syncboss\n"
"  --mcu start|stop the MCU commands only: start = init, trigger\n"
"                   (unless --no-a2), [sync], start; stop = stop; for a\n"
"                   program that streams the video nodes itself\n"
"  --selftest       check the packet encoder and exit\n",
		FRAMES_MAX, FRAMES_DEFAULT, TIMEOUT_MAX, TIMEOUT_DEFAULT,
		FPS_DEFAULT, SOF_MAX, FC_AFTER_FRAMES, Q2_FC_EXP_MIN, Q2_FC_EXP_MAX, Q2_FC_GAIN_MIN,
		Q2_FC_GAIN_MAX, BUFS_MAX, BUFS_DEFAULT, SETTLE_MS_MIN, SETTLE_MS_MAX,
		SETTLE_MS_DEFAULT);
}

static int parse_int(const char *s, int lo, int hi, int *out)
{
	char *e;
	long v;

	errno = 0;
	v = strtol(s, &e, 10);
	if (errno || e == s || *e || v < lo || v > hi)
		return -1;
	*out = (int)v;
	return 0;
}

static int parse_opts(int argc, char **argv, struct opts *o, int *selftest)
{
	int i, have_exp = 0, have_gain = 0;

	memset(o, 0, sizeof(*o));
	o->mask = Q2_CAM_MASK_ALL;
	o->frames = FRAMES_DEFAULT;
	o->timeout_s = TIMEOUT_DEFAULT;
	o->fps = FPS_DEFAULT;
	o->bufs = BUFS_DEFAULT;
	o->settle_ms = SETTLE_MS_DEFAULT;
	o->a2 = 1;
	o->width = 640;
	o->height = 481;
	o->code = MEDIA_BUS_FMT_Y10_1X10;
	o->phy_of_cam[0] = 0;
	o->phy_of_cam[1] = 1;
	o->phy_of_cam[2] = 2;
	o->phy_of_cam[3] = 3;
	o->media = "/dev/media0";
	o->sb = "/dev/syncboss0";
	o->sbctl = "/dev/syncboss_control0";
	o->sbstream = "/dev/syncboss_stream0";
	*selftest = 0;

	for (i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;

		if (!strcmp(a, "--selftest")) {
			*selftest = 1;
			continue;
		}
		if (!strcmp(a, "--dry-run")) {
			o->dry_run = 1;
			continue;
		}
		if (!strcmp(a, "--no-a2")) {
			o->a2 = 0;
			continue;
		}
		if (!strcmp(a, "--setup-only")) {
			o->setup_only = 1;
			continue;
		}
		if (!strcmp(a, "-h") || !strcmp(a, "--help"))
			return -2;
		if (!v)
			return -1;
		i++;
		if (!strcmp(a, "--cams")) {
			o->mask = q2_parse_cams(v);
			if (!o->mask)
				return -1;
		} else if (!strcmp(a, "--frames")) {
			if (parse_int(v, 1, FRAMES_MAX, &o->frames))
				return -1;
		} else if (!strcmp(a, "--timeout")) {
			if (parse_int(v, 1, TIMEOUT_MAX, &o->timeout_s))
				return -1;
		} else if (!strcmp(a, "--fps")) {
			if (parse_int(v, 1, 60, &o->fps))
				return -1;
		} else if (!strcmp(a, "--settle-ms")) {
			if (parse_int(v, SETTLE_MS_MIN, SETTLE_MS_MAX, &o->settle_ms))
				return -1;
		} else if (!strcmp(a, "--a4")) {
			if (parse_int(v, 0, 255, &o->a4_mode))
				return -1;
			o->a4 = 1;
		} else if (!strcmp(a, "--exposure")) {
			if (parse_int(v, Q2_FC_EXP_MIN, Q2_FC_EXP_MAX,
				      &o->fc_exp_us))
				return -1;
			have_exp = 1;
		} else if (!strcmp(a, "--gain")) {
			if (parse_int(v, Q2_FC_GAIN_MIN, Q2_FC_GAIN_MAX,
				      &o->fc_gain))
				return -1;
			have_gain = 1;
		} else if (!strcmp(a, "--buffers")) {
			if (parse_int(v, 2, BUFS_MAX, &o->bufs))
				return -1;
		} else if (!strcmp(a, "--a3")) {
			if (!strcmp(v, "before"))
				o->a3 = A3_BEFORE;
			else if (!strcmp(v, "after"))
				o->a3 = A3_AFTER;
			else
				return -1;
		} else if (!strcmp(a, "--sof")) {
			if (parse_int(v, 1, SOF_MAX, &o->sof))
				return -1;
		} else if (!strcmp(a, "--sbstream")) {
			o->sbstream = v;
		} else if (!strcmp(a, "--mcu")) {
			if (!strcmp(v, "start"))
				o->mcu = MCU_START;
			else if (!strcmp(v, "stop"))
				o->mcu = MCU_STOP;
			else
				return -1;
		} else if (!strcmp(a, "--out")) {
			o->out = v;
		} else if (!strcmp(a, "--media")) {
			o->media = v;
		} else if (!strcmp(a, "--sb")) {
			o->sb = v;
		} else if (!strcmp(a, "--sbctl")) {
			o->sbctl = v;
		} else if (!strcmp(a, "--size")) {
			unsigned int w, h;
			char x;

			if (sscanf(v, "%u%c%u", &w, &x, &h) != 3 || x != 'x' ||
			    w < 16 || w > 4096 || h < 16 || h > 4096)
				return -1;
			o->width = w;
			o->height = h;
		} else if (!strcmp(a, "--fmt")) {
			if (!strcmp(v, "Y8"))
				o->code = MEDIA_BUS_FMT_Y8_1X8;
			else if (!strcmp(v, "Y10"))
				o->code = MEDIA_BUS_FMT_Y10_1X10;
			else
				return -1;
		} else if (!strcmp(a, "--map")) {
			int p[4], k, seen = 0;

			if (sscanf(v, "%d,%d,%d,%d", &p[0], &p[1], &p[2],
				   &p[3]) != 4)
				return -1;
			for (k = 0; k < 4; k++) {
				if (p[k] < 0 || p[k] > 3 || (seen & (1 << p[k])))
					return -1;
				seen |= 1 << p[k];
				o->phy_of_cam[k] = p[k];
			}
		} else {
			return -1;
		}
	}
	if (have_exp != have_gain)
		return -1;	/* both or neither */
	/* 0xa3 only at the sensor's rates; the kernel refuses 0xa2 as a
	 * packet type, so --a3 sends no 0xa2 */
	if (o->a3) {
		uint64_t per = q2_period_us((unsigned int)o->fps);

		if (per < Q2_FR_PERIOD_MIN || per > Q2_FR_PERIOD_MAX)
			return -1;
		o->a2 = 0;
	}
	o->fc = have_exp;
	/* the split modes do one part each: no capture options with them */
	if ((o->setup_only || o->mcu) &&
	    (o->fc || o->out || o->dry_run || o->sof || (o->setup_only && o->mcu)))
		return -1;
	if (o->setup_only && o->a3)
		return -1;
	return 0;
}

/* ---- self test (also runs on the device build under qemu) ----------- */

static int selftest(void)
{
	static const uint8_t init_all[] = { 0x2e, 0x10, 0x04, 0x0f, 0, 0, 0 };
	static const uint8_t start_c2[] = { 0x2c, 0x13, 0x04, 0x04, 0, 0, 0 };
	static const uint8_t stop_all[] = { 0x2d, 0x14, 0x04, 0x0f, 0, 0, 0 };
	static const uint8_t trig_c0[] = { 0xa2, 0x11, 0x09,
		0x35, 0x82, 0, 0, 0, 0, 0, 0, 0x00 };
	static const uint8_t sync_c1[] = { 0xa4, 0x12, 0x05,
		0x02, 0, 0, 0, 0x01 };
	static const uint8_t fc_all[4 + 37] = { 0x03, 0x15, 0x26, 0xa1,
		0x0f, 0, 0, 0, 0x01, 0, 0, 0, 0x40, 0x1f, 0x40, 0x00 };
	uint8_t pkt[Q2_PKT_MAX], d[16] = { 0 }, r[1 + 2 * Q2_FC_REC];
	int n, fails = 0, checks = 0, op;

#define CHECK(c) do { checks++; if (!(c)) { fails++; \
	printf("oqvr-cam selftest FAIL line %d: %s\n", __LINE__, #c); } } while (0)

	n = q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_INIT, 0x0f);
	CHECK(n == 7 && !memcmp(pkt, init_all, 7));
	n = q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_START, 1u << 2);
	CHECK(n == 7 && !memcmp(pkt, start_c2, 7));
	n = q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_STOP, 0x0f);
	CHECK(n == 7 && !memcmp(pkt, stop_all, 7));
	CHECK(q2_period_us(30) == 33333);
	n = q2_pkt_trigger(pkt, sizeof(pkt), 1u << 0, q2_period_us(30));
	CHECK(n == 12 && !memcmp(pkt, trig_c0, 12));
	n = q2_pkt_trigger(pkt, sizeof(pkt), 0x0f, 33333);
	CHECK(n == 3 + 36 && pkt[2] == 36 && pkt[3 + 9 * 3 + 8] == 3);
	n = q2_pkt_sync(pkt, sizeof(pkt), 1u << 1, 1);
	CHECK(n == 8 && !memcmp(pkt, sync_c1, 8));
	/* SET_DATA 0xa1: the all-four 8000 us / gain 0x40 frame config, one
	 * record per slot tag 1..4: 03 15 95 a1, then four times the record
	 * above with its tag byte 1, 2, 3, 4 */
	n = q2_pkt_frame_config(pkt, sizeof(pkt), 0x0f, 8000, 0x40);
	CHECK(n == 152 && !memcmp(pkt, "\x03\x15\x95\xa1", 4));
	{
		uint8_t want[Q2_FC_REC];
		int k;

		for (k = 0; k < 4; k++) {
			memcpy(want, fc_all + 4, Q2_FC_REC);
			want[4] = (uint8_t)(k + 1);
			CHECK(!memcmp(pkt + 4 + k * Q2_FC_REC, want, Q2_FC_REC));
		}
	}
	CHECK(q2_pkt_frame_config(pkt, sizeof(pkt), 1, 38, 16) == 152);
	CHECK(q2_pkt_frame_config(pkt, sizeof(pkt), 8, 12000, 248) == 152);
	CHECK(q2_pkt_frame_config(pkt, 151, 0x0f, 8000, 64) < 0);
	CHECK(q2_pkt_frame_config(pkt, sizeof(pkt), 0, 8000, 64) < 0);
	CHECK(q2_pkt_frame_config(pkt, sizeof(pkt), 0x10, 8000, 64) < 0);
	CHECK(q2_pkt_frame_config(pkt, sizeof(pkt), 0x1f, 8000, 64) < 0);
	CHECK(q2_pkt_frame_config(pkt, sizeof(pkt), 1, 37, 64) < 0);
	CHECK(q2_pkt_frame_config(pkt, sizeof(pkt), 1, 12001, 64) < 0);
	CHECK(q2_pkt_frame_config(pkt, sizeof(pkt), 1, 8000, 15) < 0);
	CHECK(q2_pkt_frame_config(pkt, sizeof(pkt), 1, 8000, 249) < 0);
	CHECK(q2_pkt_frame_config(pkt, sizeof(pkt), 1, 8000, 0) < 0);
	CHECK(q2_pkt_frame_config(pkt, sizeof(pkt), 1, 0x10000 + 8000, 64) < 0);
	/* the raw builder checks the item and every record: tag, tail
	 * bytes, count */
	r[0] = 0xa1;
	memcpy(r + 1, fc_all + 4, Q2_FC_REC);
	memcpy(r + 1 + Q2_FC_REC, fc_all + 4, Q2_FC_REC);
	n = q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 1 + 2 * Q2_FC_REC);
	CHECK(n == 78 && pkt[0] == 0x03 && pkt[1] == 0x15 && pkt[2] == 75 &&
	      pkt[3] == 0xa1);
	for (op = 0; op < 256; op++) {		/* tag 1..4 only */
		r[1 + Q2_FC_REC + 4] = (uint8_t)op;
		n = q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 1 + 2 * Q2_FC_REC);
		CHECK(op >= 1 && op <= 4 ? n == 78 : n < 0);
	}
	r[1 + Q2_FC_REC + 4] = 1;
	r[1 + Q2_FC_REC + 5] = 1;	/* tag 0x101: the upper tag bytes */
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 1 + 2 * Q2_FC_REC) < 0);
	r[1 + Q2_FC_REC + 5] = 0;
	r[1 + Q2_FC_REC + 7] = 1;
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 1 + 2 * Q2_FC_REC) < 0);
	r[1 + Q2_FC_REC + 7] = 0;
	r[1 + Q2_FC_REC + 16] = 1;	/* n_extra */
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 1 + 2 * Q2_FC_REC) < 0);
	r[1 + Q2_FC_REC + 16] = 0;
	r[1 + Q2_FC_REC + 12] = 1;	/* the unused u32 */
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 1 + 2 * Q2_FC_REC) < 0);
	r[1 + Q2_FC_REC + 12] = 0;
	r[2 * Q2_FC_REC] = 1;		/* the last extra byte */
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 1 + 2 * Q2_FC_REC) < 0);
	r[2 * Q2_FC_REC] = 0;
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 1 + 2 * Q2_FC_REC) == 78);
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, r, Q2_FC_REC) < 0);
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 2 + Q2_FC_REC) < 0);
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 1) < 0);
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 0) < 0);
	/* SET_DATA: item 0xa1 only; the record alone is no packet */
	for (op = 0; op < 256; op++) {
		r[0] = (uint8_t)op;
		n = q2_pkt_build(pkt, sizeof(pkt), 0x03, r, 1 + Q2_FC_REC);
		CHECK(op == 0xa1 ? n == 41 : n < 0);
	}
	r[0] = 0xa1;
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, r + 1, Q2_FC_REC) < 0);
	{	/* 1..4 records, not 5 or more */
		uint8_t seven[1 + 7 * Q2_FC_REC];
		int k;

		seven[0] = 0xa1;
		for (k = 0; k < 7; k++)
			memcpy(seven + 1 + k * Q2_FC_REC, fc_all + 4,
			       Q2_FC_REC);
		for (k = 1; k <= 7; k++) {
			n = q2_pkt_build(pkt, sizeof(pkt), 0x03, seven,
					 1 + (size_t)k * Q2_FC_REC);
			CHECK(k <= 4 ? n == 4 + k * Q2_FC_REC : n < 0);
		}
	}
	/* SET_DATA 0xa3 frame rate: one entry {mask, period us}, its own
	 * seq; 1..4 entries, masks within 0xf, periods 16666..33334 only */
	{
		static const uint8_t fr_c12[] = { 0x03, 0x16, 0x09, 0xa3,
			0x06, 0, 0, 0, 0x35, 0x82, 0, 0 };
		uint8_t e[1 + 5 * Q2_FR_REC];
		int k;

		n = q2_pkt_frame_rate(pkt, sizeof(pkt), 0x06, q2_period_us(30));
		CHECK(n == 12 && !memcmp(pkt, fr_c12, 12));
		CHECK(!strcmp(q2_pkt_name(pkt), "frame_rate"));
		CHECK(q2_pkt_frame_rate(pkt, sizeof(pkt), 0x0f, q2_period_us(60)) == 12 &&
		      q2_get_le32(pkt + 8) == 16666);
		CHECK(q2_pkt_frame_rate(pkt, sizeof(pkt), 1, 16665) < 0);
		CHECK(q2_pkt_frame_rate(pkt, sizeof(pkt), 1, 33334) == 12);
		CHECK(q2_pkt_frame_rate(pkt, sizeof(pkt), 1, 33335) < 0);
		CHECK(q2_pkt_frame_rate(pkt, sizeof(pkt), 1, 0x100000000ull + 20000) < 0);
		CHECK(q2_pkt_frame_rate(pkt, sizeof(pkt), 0, 20000) < 0);
		CHECK(q2_pkt_frame_rate(pkt, sizeof(pkt), 0x10, 20000) < 0);
		CHECK(q2_pkt_frame_rate(pkt, sizeof(pkt), 0x1f, 20000) < 0);
		CHECK(q2_pkt_frame_rate(pkt, 11, 1, 20000) < 0);
		CHECK(q2_period_us(29) > Q2_FR_PERIOD_MAX && q2_period_us(61) < Q2_FR_PERIOD_MIN);
		e[0] = 0xa3;
		for (k = 0; k < 5; k++) {
			q2_put_le32(e + 1 + k * Q2_FR_REC, 1u << (k % 4));
			q2_put_le32(e + 5 + k * Q2_FR_REC, 33333);
		}
		for (k = 1; k <= 5; k++) {
			n = q2_pkt_build(pkt, sizeof(pkt), 0x03, e, 1 + (size_t)k * Q2_FR_REC);
			CHECK(k <= 4 ? n == 4 + k * Q2_FR_REC && pkt[1] == 0x16 : n < 0);
		}
		CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, e, 1 + Q2_FR_REC - 1) < 0);
		CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, e, 1 + Q2_FR_REC + 4) < 0);
		CHECK(q2_pkt_build(pkt, sizeof(pkt), 0x03, e, 1) < 0);
		CHECK(q2_pkt_build(pkt, sizeof(pkt), 0xa3, e + 1, Q2_FR_REC) < 0);
		/* the frame config keeps its seq and name */
		n = q2_pkt_frame_config(pkt, sizeof(pkt), 0x0f, 8000, 0x40);
		CHECK(n == 152 && pkt[1] == 0x15 && !strcmp(q2_pkt_name(pkt), "frame_config"));
		CHECK(!strcmp(q2_pkt_name(start_c2), "start"));
	}
	/* stream records: header 2/12, then type, seq, len, data */
	{
		uint8_t rec[12 + 3 + 9 + 4] = { 2, 12, 0, 1 };
		size_t h = 0;

		rec[12] = 0xe0;
		rec[14] = 9;
		CHECK(q2_rec_split(rec, 24, &h) == 24 && h == 12);
		CHECK(q2_rec_split(rec, 28, &h) == 24);
		CHECK(q2_rec_split(rec, 23, &h) == 0 && q2_rec_split(rec, 14, &h) == 0 &&
		      q2_rec_split(rec, 1, &h) == 0);
		rec[0] = 3;
		CHECK(q2_rec_split(rec, 24, &h) < 0);
		rec[0] = 2;
		rec[1] = 11;
		CHECK(q2_rec_split(rec, 24, &h) < 0);
		rec[1] = 65;
		CHECK(q2_rec_split(rec, 24, &h) < 0);
		q2_put_le32(rec + 4, 0x89abcdefu);
		q2_put_le32(rec + 8, 0x01234567u);
		CHECK(q2_get_le64(rec + 4) == 0x0123456789abcdefull);
	}
	/* row 0: exposure lines from values 6, 7 (10-bit: register x 4) */
	CHECK(q2_row0_lines(0, 208, 10) == 52);
	CHECK(q2_row0_lines(4, 872, 10) == 474);
	CHECK(q2_row0_lines(4, 664, 10) == 422);
	CHECK(q2_row0_lines(4, 656, 10) == 420);
	CHECK(q2_row0_lines(1, 0xa4, 8) == 420);
	CHECK(q2_row0_lines(1023, 1023, 10) == 0xffff);
	CHECK(q2_row0_reg(256, 10) == 0x40 && q2_row0_reg(64, 10) == 0x10);
	{	/* the verdict from the per-frame changed flags */
		static const uint8_t all0[] = { 1, 1, 1, 1, 1, 1 };
		static const uint8_t all2[] = { 0, 0, 1, 1, 1, 1 };
		static const uint8_t late[] = { 0, 0, 0, 1, 1, 1 };
		static const uint8_t q4[] = { 0, 0, 0, 1, 0, 0, 0, 1, 0, 0 };
		static const uint8_t q4b[] = { 1, 0, 0, 0, 1, 0 };
		static const uint8_t one[] = { 0, 0, 0, 1, 0, 0, 0 };
		static const uint8_t gap[] = { 1, 1, 0, 1, 1, 1 };
		static const uint8_t q4x[] = { 1, 0, 0, 0, 1, 1, 0, 0 };
		static const uint8_t none[] = { 0, 0, 0, 0 };

		CHECK(q2_fc_pattern(all0, 6) == Q2_FCP_ALL);
		CHECK(q2_fc_pattern(all2, 6) == Q2_FCP_ALL);
		CHECK(q2_fc_pattern(late, 6) == Q2_FCP_OTHER);
		CHECK(q2_fc_pattern(q4, 10) == Q2_FCP_1IN4);
		CHECK(q2_fc_pattern(q4b, 6) == Q2_FCP_1IN4);
		CHECK(q2_fc_pattern(one, 7) == Q2_FCP_OTHER);
		CHECK(q2_fc_pattern(gap, 6) == Q2_FCP_OTHER);
		CHECK(q2_fc_pattern(q4x, 8) == Q2_FCP_OTHER);
		CHECK(q2_fc_pattern(none, 4) == Q2_FCP_NONE);
		CHECK(q2_fc_pattern(none, 0) == Q2_FCP_NONE);
		CHECK(!strcmp(q2_fc_pattern_name(Q2_FCP_1IN4), "1in4") &&
		      !strcmp(q2_fc_pattern_name(Q2_FCP_ALL), "all") &&
		      !strcmp(q2_fc_pattern_name(Q2_FCP_NONE), "none") &&
		      !strcmp(q2_fc_pattern_name(Q2_FCP_OTHER), "other"));
	}
	/* nothing outside the six types (0xa1 is no type), no empty or
	 * foreign masks */
	d[0] = 1;
	for (op = 0; op < 256; op++) {
		int ok = op == 0x2c || op == 0x2d || op == 0x2e || op == 0xa2 ||
			 op == 0xa4 || op == 0x03;

		n = q2_pkt_build(pkt, sizeof(pkt), (uint8_t)op,
				 op == 0x03 ? fc_all + 3 : d,
				 op == 0x03 ? 38 : op == 0xa2 ? 9 :
				 op == 0xa4 ? 5 : 4);
		CHECK(ok ? n > 0 : n < 0);
	}
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0xa1, fc_all + 4, 37) < 0);
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0xa1, fc_all + 3, 38) < 0);
	CHECK(q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_INIT, 0) < 0);
	CHECK(q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_INIT, 0x10) < 0);
	CHECK(q2_pkt_mask(pkt, sizeof(pkt), 0x6e, 1) < 0);
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0xa2, d, 8) < 0);
	CHECK(q2_pkt_build(pkt, sizeof(pkt), 0xa4, d, 4) < 0);
#undef CHECK
	printf("oqvr-cam selftest %s checks=%d fails=%d\n", fails ? "FAIL" : "ok",
	       checks, fails);
	return fails ? 1 : 0;
}

/* ---- main ----------------------------------------------------------- */

static void print_route(const struct route *r)
{
	say("oqvr-cam route cam=%d sensor='%s' %s phy=%d %s %s %s video=%s\n",
	    r->cam, r->n_sensor, r->dev_sensor, r->phy, r->dev_phy, r->dev_csid,
	    r->dev_rdi, r->dev_video);
}

static void cam_report(const struct cam *c, int requested)
{
	double fps = 0, mean = 0;
	const char *status;

	if (c->frames >= 2 && c->ts_last_ns > c->ts_first_ns)
		fps = (double)(c->frames - 1) * 1e9 /
		      (double)(c->ts_last_ns - c->ts_first_ns);
	if (c->pix_n)
		mean = c->pix_sum / (double)c->pix_n;
	status = !c->frames ? "noframes" :
		 c->frames < (unsigned int)requested ? "short" : "ok";
	say("oqvr-cam cam=%d frames=%u req=%d fps=%.2f dt_min_ms=%.2f "
	    "dt_max_ms=%.2f dropped=%u short_bytes=%u fmt=%s %ux%u bits=%d "
	    "mean=%.2f min=%u max=%u first=%s last=%s status=%s\n",
	    c->r.cam, c->frames, requested, fps,
	    c->frames >= 2 ? c->dt_min_ns / 1e6 : 0.0,
	    c->frames >= 2 ? c->dt_max_ns / 1e6 : 0.0, c->dropped,
	    c->short_bytes, code_name(c->code), c->width, c->height, c->bits,
	    mean, c->frames ? c->pix_min : 0, c->frames ? c->pix_max : 0,
	    c->first_path[0] ? c->first_path : "-",
	    c->last_path[0] ? c->last_path : "-", status);
}

static void dequeue(struct cam *c, const struct opts *o, uint64_t fc_ns)
{
	struct v4l2_plane pl;
	struct v4l2_buffer b;
	const uint8_t *img;
	uint64_t ts;

	for (;;) {
		memset(&b, 0, sizeof(b));
		memset(&pl, 0, sizeof(pl));
		b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
		b.memory = V4L2_MEMORY_MMAP;
		b.m.planes = &pl;
		b.length = 1;
		if (xioctl(c->vfd, VIDIOC_DQBUF, &b) < 0)
			return;	/* EAGAIN: nothing more queued */
		if (b.index >= c->nbufs)
			return;
		img = c->b[b.index].p;
		if (!c->done && !(b.flags & V4L2_BUF_FLAG_ERROR)) {
			ts = (uint64_t)b.timestamp.tv_sec * 1000000000ull +
			     (uint64_t)b.timestamp.tv_usec * 1000ull;
			if (pl.bytesused < c->bpl * c->height)
				c->short_bytes++;
			if (!c->frames) {
				c->seq_first = b.sequence;
				c->ts_first_ns = ts;
				c->dt_min_ns = UINT64_MAX;
				c->pix_min = UINT_MAX;
				if (o->out) {
					snprintf(c->first_path,
						 sizeof(c->first_path),
						 "%s/cam%d-first.pgm", o->out,
						 c->r.cam);
					if (write_pgm(c, img, c->first_path))
						snprintf(c->first_path,
							 sizeof(c->first_path),
							 "write-failed");
				}
			} else {
				uint64_t dt = ts > c->ts_last_ns ?
					      ts - c->ts_last_ns : 0;

				if (dt < c->dt_min_ns)
					c->dt_min_ns = dt;
				if (dt > c->dt_max_ns)
					c->dt_max_ns = dt;
				if (b.sequence > c->seq_last + 1)
					c->dropped += b.sequence -
						      c->seq_last - 1;
			}
			c->ts_last_ns = ts;
			c->seq_last = b.sequence;
			fc_track(c, ts, fc_ns,
				 frame_line(c, img, b.sequence, ts));
			frame_stats(c, img);
			memcpy(c->last, img, c->sizeimage);
			c->frames++;
			if (c->frames >= (unsigned int)o->frames)
				c->done = 1;
		}
		if (xioctl(c->vfd, VIDIOC_QBUF, &b) < 0)
			return;
	}
}

/*
 * The frame config: @t0 is the 0x2c reply (the frame-time origin). Returns
 * the time of the outcome, from which on frames count as after it (also for
 * a refused or failed send: then nothing should change), or 0 if the
 * encoder refused it.
 */
static uint64_t fc_send(struct sb *s, const struct opts *o, uint32_t mask,
			uint64_t t0)
{
	uint8_t pkt[Q2_PKT_MAX];
	uint64_t t;
	int n, rc;

	n = q2_pkt_frame_config(pkt, sizeof(pkt), mask,
				(unsigned int)o->fc_exp_us,
				(unsigned int)o->fc_gain);
	if (n < 0) {
		say("oqvr-cam fc encode refused exp_us=%d gain=%d\n",
		    o->fc_exp_us, o->fc_gain);
		return 0;
	}
	rc = sb_send(s, pkt, n, mask, REPLY_MS);
	t = now_ns();
	say("oqvr-cam fc exp_us=%d gain=%d recs=%d after_frames=%d result=%s "
	    "t_ms=%.1f\n", o->fc_exp_us, o->fc_gain, Q2_FC_NTAGS,
	    FC_AFTER_FRAMES, rc == 0 ? "ok" : rc == 1 ? "status" :
	    rc == -1 ? "refused" : "noreply", (double)(t - t0) / 1e6);
	return t;
}

/*
 * --mcu start|stop: only the MCU camera commands, for a program that holds
 * the video nodes (set up with --setup-only) and streams them itself. start
 * runs after its STREAMON: init -> trigger -> [sync] -> start, the same
 * packets as a capture; on a failure after a command reached the driver, a
 * stop. stop runs before its STREAMOFF. The cameras stay started after a
 * successful start: the other program's syncboss0 keeps the MCU up, and the
 * driver stops them at the last close anyway.
 */
static int mcu_only(const struct opts *o)
{
	struct sb s = { .fd = -1, .cfd = -1 };
	uint8_t pkt[Q2_PKT_MAX];
	char why[120] = "";
	int n, rc = EXIT_SETUP;

	install_signals();
	say("oqvr-cam %s mcu=%s cams=0x%x fps=%d a2=%d a3=%s a4=%s settle-ms=%d\n",
	    Q2CAM_VERSION, o->mcu == MCU_START ? "start" : "stop", o->mask,
	    o->fps, o->a2, o->a3 == A3_BEFORE ? "before" :
	    o->a3 == A3_AFTER ? "after" : "off", o->a4 ? "on" : "off",
	    o->settle_ms);
	q2_alarm(SETUP_ALARM_S);
	s.cfd = q2_open(o->sbctl, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (s.cfd < 0) {
		snprintf(why, sizeof(why), "open %s: %s", o->sbctl, strerror(errno));
		goto out;
	}
	s.fd = q2_open(o->sb, O_WRONLY | O_CLOEXEC);
	if (s.fd < 0) {
		snprintf(why, sizeof(why), "open %s: %s", o->sb, strerror(errno));
		goto out;
	}
	if (o->mcu == MCU_STOP) {
		n = q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_STOP, o->mask);
		if (n < 0 || sb_send(&s, pkt, n, o->mask, REPLY_MS) != 0)
			snprintf(why, sizeof(why), "stop 0x2d failed");
		else
			rc = EXIT_OK;
		goto out;
	}
	q2_usleep((useconds_t)o->settle_ms * 1000);
	n = q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_INIT, o->mask);
	if (stop_requested() || n < 0 ||
	    sb_send(&s, pkt, n, o->mask, REPLY_MS_INIT) != 0) {
		snprintf(why, sizeof(why), "init 0x2e failed");
		goto fail;
	}
	if (o->a3 == A3_BEFORE &&
	    (stop_requested() || a3_send(&s, o, o->mask, "before") != 0)) {
		snprintf(why, sizeof(why), "frame rate 0xa3 failed");
		goto fail;
	}
	if (o->a2 && !stop_requested()) {
		n = q2_pkt_trigger(pkt, sizeof(pkt), o->mask, q2_period_us(o->fps));
		if (n > 0)
			sb_send(&s, pkt, n, o->mask, REPLY_MS);	/* not required */
	}
	if (o->a4 && !stop_requested()) {
		n = q2_pkt_sync(pkt, sizeof(pkt), o->mask, (uint8_t)o->a4_mode);
		if (n > 0)
			sb_send(&s, pkt, n, o->mask, REPLY_MS);	/* not required */
	}
	n = q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_START, o->mask);
	if (stop_requested() || n < 0 ||
	    sb_send(&s, pkt, n, o->mask, REPLY_MS) != 0) {
		snprintf(why, sizeof(why), "start 0x2c failed");
		goto fail;
	}
	if (o->a3 == A3_AFTER &&
	    (stop_requested() || a3_send(&s, o, o->mask, "after") != 0)) {
		snprintf(why, sizeof(why), "frame rate 0xa3 failed");
		goto fail;
	}
	rc = EXIT_OK;
	goto out;
fail:
	if (s.cmds_sent) {
		n = q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_STOP, o->mask);
		if (n > 0)
			sb_send(&s, pkt, n, o->mask, REPLY_MS);
	}
out:
	if (s.fd >= 0)
		q2_close(s.fd);
	if (s.cfd >= 0)
		q2_close(s.cfd);
	q2_alarm(0);
	if (rc != EXIT_OK)
		say("oqvr-cam mcu failed: %s\n", why[0] ? why :
		    g_stop ? "signal" : g_alarm ? "timeout" : "?");
	say("oqvr-cam result exit=%d\n", rc);
	return rc;
}

int main(int argc, char **argv)
{
	struct cam cams[Q2_NCAMS];
	struct topo t;
	struct opts o;
	struct sb s = { .fd = -1, .cfd = -1 };
	static struct sofmon sm;
	uint8_t pkt[Q2_PKT_MAX];
	char why[160] = "";
	int mfd = -1, selftest_only, rc, ncam = 0, i, n;
	int exit_code = EXIT_SETUP, started = 0, cleanup_bad = 0, keep_links = 0;
	int fc_pending;
	uint32_t mask;
	uint64_t deadline, fc_ns = 0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	prctl(PR_SET_NAME, "oqvr-cam", 0, 0, 0);
	memset(&t, 0, sizeof(t));
	memset(cams, 0, sizeof(cams));
	for (i = 0; i < Q2_NCAMS; i++)
		cams[i].vfd = -1;

	rc = parse_opts(argc, argv, &o, &selftest_only);
	if (rc == -2) {
		usage(stdout);
		return EXIT_OK;
	}
	if (rc) {
		usage(stderr);
		return EXIT_USAGE;
	}
	if (selftest_only)
		return selftest() ? EXIT_USAGE : EXIT_OK;
	if (o.mcu)
		return mcu_only(&o);
	mask = o.mask;
	fc_pending = o.fc;

	install_signals();
	say("oqvr-cam %s cams=0x%x frames=%d timeout=%d fps=%d a2=%d a3=%s sof=%d a4=%s "
	    "fmt=%s %ux%u out=%s dry-run=%d settle-ms=%d fc=", Q2CAM_VERSION,
	    mask, o.frames, o.timeout_s, o.fps, o.a2, (o.a3 == A3_BEFORE ? "before" : o.a3 == A3_AFTER ? "after" : "off"), o.sof,
	    o.a4 ? "on" : "off",
	    code_name(o.code), o.width, o.height, o.out ? o.out : "-", o.dry_run,
	    o.settle_ms);
	if (o.fc)
		say("%dus/%d\n", o.fc_exp_us, o.fc_gain);
	else
		say("off\n");
	q2_alarm(SETUP_ALARM_S);

	/* 1. media graph: resolve the routes (read only) */
	mfd = q2_open(o.media, O_RDWR | O_CLOEXEC);
	if (mfd < 0) {
		snprintf(why, sizeof(why), "open %s: %s", o.media,
			 strerror(errno));
		goto out;
	}
	if (topo_get(mfd, &t) < 0) {
		snprintf(why, sizeof(why), "G_TOPOLOGY: %s", strerror(errno));
		goto out;
	}
	for (i = 0; i < Q2_NCAMS; i++) {
		struct cam *c;

		if (!(mask & (1u << i)))
			continue;
		c = &cams[ncam];
		if (route_resolve(&t, i, o.phy_of_cam[i], &c->r, why,
				  sizeof(why)) ||
		    route_devnodes(&t, &c->r, why, sizeof(why))) {
			say("oqvr-cam cam=%d route: %s\n", i, why);
			snprintf(why, sizeof(why), "cam%d route", i);
			goto out;
		}
		print_route(&c->r);
		ncam++;
	}
	if (o.dry_run) {
		exit_code = EXIT_OK;
		goto out;
	}

	/* 2. links and formats (no power yet) */
	for (i = 0; i < ncam; i++) {
		struct cam *c = &cams[i];
		struct link_ref *l[2] = { &c->r.l_phy_csid, &c->r.l_csid_rdi };
		int k;

		if (links_clear_into(mfd, &t, c->r.e_csid, c->r.e_phy) ||
		    links_clear_into(mfd, &t, c->r.e_rdi, c->r.e_csid)) {
			snprintf(why, sizeof(why), "cam%d: clearing old links: %s",
				 c->r.cam, strerror(errno));
			goto out;
		}
		for (k = 0; k < 2; k++) {
			if (l[k]->flags_before & MEDIA_LNK_FL_ENABLED)
				continue;
			if (link_set(mfd, l[k], 1) < 0) {
				snprintf(why, sizeof(why), "cam%d: link enable: %s",
					 c->r.cam, strerror(errno));
				goto out;
			}
			l[k]->changed = 1;
		}
		if (formats_set(c, &o, why, sizeof(why)) ||
		    video_setup(c, &o, why, sizeof(why))) {
			char w2[160];

			snprintf(w2, sizeof(w2), "cam%d: %s", c->r.cam, why);
			memcpy(why, w2, sizeof(why));
			goto out;
		}
		say("oqvr-cam cam=%d setup fmt=%s %ux%u pixfmt=%.4s bpl=%u size=%u "
		    "bufs=%u\n", c->r.cam, code_name(c->code), c->width,
		    c->height, (const char *)&c->pixfmt, c->bpl, c->sizeimage,
		    c->nbufs);
	}
	if (stop_requested())
		goto out;
	if (o.setup_only) {
		/* links stay enabled; the buffers go with the video fds */
		char list[4 * 64 + 4];
		size_t lo = 0;

		list[0] = 0;
		for (i = 0; i < ncam && lo < sizeof(list); i++)
			lo += (size_t)snprintf(list + lo, sizeof(list) - lo,
					       "%s%s", i ? "," : "",
					       cams[i].r.dev_video);
		say("oqvr-cam nodes=%s\n", list);
		keep_links = 1;
		exit_code = EXIT_OK;
		goto out;
	}

	/* 3. syncboss: reader first, so no reply is missed */
	s.cfd = q2_open(o.sbctl, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (s.cfd < 0) {
		snprintf(why, sizeof(why), "open %s: %s", o.sbctl,
			 strerror(errno));
		goto out;
	}
	s.fd = q2_open(o.sb, O_WRONLY | O_CLOEXEC);
	if (s.fd < 0) {
		snprintf(why, sizeof(why), "open %s: %s", o.sb,
			 strerror(errno));
		goto out;
	}
	say("oqvr-cam sb open ok\n");
	sof_open(&sm, &o);	/* --sof: the stream0 reader, before any command */

	/* 4. stream on: powers the sensors and arms CSID/VFE */
	for (i = 0; i < ncam; i++) {
		int type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;

		if (xioctl(cams[i].vfd, VIDIOC_STREAMON, &type) < 0) {
			snprintf(why, sizeof(why), "cam%d STREAMON: %s",
				 cams[i].r.cam, strerror(errno));
			goto out;
		}
		cams[i].streaming = 1;
	}
	say("oqvr-cam streamon ok cams=0x%x\n", mask);
	if (stop_requested())
		goto out;

	/* 4b. let the sensors' supplies and MCLK settle before the MCU's init */
	q2_usleep((useconds_t)o.settle_ms * 1000);
	say("oqvr-cam settle ms=%d\n", o.settle_ms);
	if (stop_requested())
		goto out;

	/* 5. MCU: init -> [0xa3 rate] -> trigger -> [sync] -> start -> [0xa3] */
	n = q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_INIT, mask);
	if (n < 0 || sb_send(&s, pkt, n, mask, REPLY_MS_INIT) != 0) {
		snprintf(why, sizeof(why), "init 0x2e failed");
		goto out;
	}
	if (o.a3 == A3_BEFORE &&
	    (stop_requested() || a3_send(&s, &o, mask, "before") != 0)) {
		snprintf(why, sizeof(why), "frame rate 0xa3 failed");
		goto out;
	}
	if (o.a2 && !stop_requested()) {
		n = q2_pkt_trigger(pkt, sizeof(pkt), mask, q2_period_us(o.fps));
		if (n < 0) {
			snprintf(why, sizeof(why), "trigger encode");
			goto out;
		}
		sb_send(&s, pkt, n, mask, REPLY_MS);	/* not required */
	}
	if (o.a4 && !stop_requested()) {
		n = q2_pkt_sync(pkt, sizeof(pkt), mask, (uint8_t)o.a4_mode);
		if (n < 0) {
			snprintf(why, sizeof(why), "sync encode");
			goto out;
		}
		sb_send(&s, pkt, n, mask, REPLY_MS);	/* not required */
	}
	if (stop_requested())
		goto out;
	n = q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_START, mask);
	if (n < 0 || sb_send(&s, pkt, n, mask, REPLY_MS) != 0) {
		snprintf(why, sizeof(why), "start 0x2c failed");
		goto out;
	}
	started = 1;
	if (o.a3 == A3_AFTER &&
	    (stop_requested() || a3_send(&s, &o, mask, "after") != 0)) {
		snprintf(why, sizeof(why), "frame rate 0xa3 failed");
		exit_code = EXIT_SETUP;
		goto out;
	}
	{
		uint64_t t0 = now_ns();

		for (i = 0; i < ncam; i++)
			cams[i].t0_ns = t0;
	}
	q2_alarm(0);

	/* 6. capture */
	deadline = now_ns() + (uint64_t)o.timeout_s * 1000000000ull;
	while (!stop_requested()) {
		struct pollfd p[Q2_NCAMS + 1];
		int np = 0, left;
		uint64_t now = now_ns();

		for (i = 0; i < ncam; i++)
			if (!cams[i].done) {
				p[np].fd = cams[i].vfd;
				p[np].events = POLLIN;
				p[np].revents = 0;
				np++;
			}
		if (!np || now >= deadline)
			break;
		if (sm.fd >= 0) {	/* last, so the cameras keep slots 0.. */
			p[np].fd = sm.fd;
			p[np].events = POLLIN;
			p[np].revents = 0;
			np++;
		}
		left = (int)((deadline - now) / 1000000) + 1;
		if (q2_poll(p, np, left > 200 ? 200 : left) <= 0)
			continue;
		sof_poll(&sm, &o);
		for (i = 0; i < ncam; i++)
			if (!cams[i].done)
				dequeue(&cams[i], &o, fc_ns);
		/* 6b. on request, once every camera has FC_AFTER_FRAMES
		 * frames: one SET_DATA 0xa1 frame config, four records (slot
		 * tags 1..4); its outcome is a record */
		if (fc_pending && !stop_requested()) {
			int waiting = 0, live = 0;

			for (i = 0; i < ncam; i++) {
				waiting |= cams[i].frames < FC_AFTER_FRAMES;
				live |= !cams[i].done;
			}
			if (!waiting && live) {
				fc_pending = 0;
				fc_ns = fc_send(&s, &o, mask, cams[0].t0_ns);
			}
		}
	}
	if (fc_pending)
		say("oqvr-cam fc exp_us=%d gain=%d recs=%d result=notsent\n",
		    o.fc_exp_us, o.fc_gain, Q2_FC_NTAGS);
	exit_code = EXIT_OK;
	for (i = 0; i < ncam; i++)
		if (!cams[i].frames)
			exit_code = EXIT_NOFRAMES;
	why[0] = 0;

out:
	/* 7. cleanup, always: stop, stream off, links back, close */
	g_in_cleanup = 1;
	q2_alarm(CLEANUP_ALARM_S);
	if (exit_code == EXIT_SETUP)
		say("oqvr-cam setup failed: %s\n", why[0] ? why :
		    g_stop ? "signal" : g_alarm ? "setup timeout" : "?");
	if (g_stop)
		say("oqvr-cam interrupted signal=%d\n", (int)g_stop);
	if (s.fd >= 0 && s.cmds_sent) {
		n = q2_pkt_mask(pkt, sizeof(pkt), Q2_OP_CAM_STOP, mask);
		rc = sb_send(&s, pkt, n, mask, REPLY_MS);
		if (rc == -1)
			cleanup_bad = 1;
	}
	for (i = 0; i < ncam; i++) {
		struct cam *c = &cams[i];
		unsigned int k;

		if (c->streaming) {
			int type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;

			if (q2_ioctl(c->vfd, VIDIOC_STREAMOFF, &type) < 0) {
				say("oqvr-cam cam=%d streamoff failed: %s\n",
				    c->r.cam, strerror(errno));
				cleanup_bad = 1;
			}
			c->streaming = 0;
		}
		if (started && o.out && c->frames) {
			snprintf(c->last_path, sizeof(c->last_path),
				 "%s/cam%d-last.pgm", o.out, c->r.cam);
			if (write_pgm(c, c->last, c->last_path))
				snprintf(c->last_path, sizeof(c->last_path),
					 "write-failed");
		}
		for (k = 0; k < c->nbufs; k++)
			if (c->b[k].p)
				q2_munmap(c->b[k].p, c->b[k].len);
		if (c->vfd >= 0)
			q2_close(c->vfd);
		c->vfd = -1;
	}
	if (o.sof && s.fd >= 0)
		sof_report(&sm, &o);	/* before the close: what came till the stop */
	if (s.fd >= 0)
		q2_close(s.fd);	/* the driver stops the cameras and the MCU */
	if (s.cfd >= 0)
		q2_close(s.cfd);
	for (i = 0; i < ncam && mfd >= 0 && !keep_links; i++) {
		struct link_ref *l[2] = { &cams[i].r.l_csid_rdi,
					  &cams[i].r.l_phy_csid };
		int k;

		for (k = 0; k < 2; k++)
			if (l[k]->changed && link_set(mfd, l[k], 0) < 0) {
				say("oqvr-cam cam=%d link restore failed: %s\n",
				    cams[i].r.cam, strerror(errno));
				cleanup_bad = 1;
			}
	}
	if (mfd >= 0)
		q2_close(mfd);
	q2_alarm(0);
	g_in_cleanup = 0;
	say("oqvr-cam cleanup status=%s stop=%s\n", cleanup_bad ? "failed" : "ok",
	    s.cmds_sent ? "sent" : "not-needed");

	if (started)
		for (i = 0; i < ncam; i++)
			cam_report(&cams[i], o.frames);
	else if ((!o.dry_run && !o.setup_only) || exit_code != EXIT_OK)
		for (i = 0; i < Q2_NCAMS; i++)
			if (mask & (1u << i))
				say("oqvr-cam cam=%d frames=0 req=%d status=setup\n",
				    i, o.frames);
	if (started && o.fc)
		for (i = 0; i < ncam; i++)
			fc_report(&cams[i]);
	for (i = 0; i < ncam; i++)
		free(cams[i].last);
	topo_free(&t);
	if (exit_code == EXIT_OK && cleanup_bad)
		exit_code = EXIT_CLEANUP;
	say("oqvr-cam result exit=%d\n", exit_code);
	return exit_code;
}
