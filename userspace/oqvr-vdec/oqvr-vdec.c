// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-vdec: decode an H.264 or HEVC Annex-B file through a V4L2 stateful
 * memory-to-memory decoder (the qcom venus driver on the Quest 2) and report
 * frames, throughput, per-frame latency and an MD5 of the visible NV12 output.
 *
 *   oqvr-vdec [options] FILE
 *   oqvr-vdec --list [-d DEV]
 *   oqvr-vdec --selftest
 *
 * Only V4L2 ioctls on the video node; no other device is opened. See README.md.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <linux/videodev2.h>

#define MAX_OUT_BUFS	8
#define MAX_CAP_BUFS	32
#define MAX_LOOPS	100
#define MAX_SECONDS	600
#define DEF_SECONDS	60
#define SRC_CHANGE_S	10

/* ---------------------------------------------------------------- MD5 (RFC 1321) */

struct md5 {
	uint32_t h[4];
	uint64_t len;
	uint8_t buf[64];
	size_t n;
};

static const uint32_t md5_k[64] = {
	0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
	0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
	0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
	0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
	0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
	0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
	0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
	0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
};
static const uint8_t md5_r[64] = {
	7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
	5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
	4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
	6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
};

static void md5_init(struct md5 *m)
{
	m->h[0] = 0x67452301;
	m->h[1] = 0xefcdab89;
	m->h[2] = 0x98badcfe;
	m->h[3] = 0x10325476;
	m->len = 0;
	m->n = 0;
}

static void md5_block(struct md5 *m, const uint8_t *p)
{
	uint32_t w[16], a = m->h[0], b = m->h[1], c = m->h[2], d = m->h[3];
	int i;

	for (i = 0; i < 16; i++)
		w[i] = (uint32_t)p[4 * i] | (uint32_t)p[4 * i + 1] << 8 |
		       (uint32_t)p[4 * i + 2] << 16 | (uint32_t)p[4 * i + 3] << 24;
	for (i = 0; i < 64; i++) {
		uint32_t f, t;
		int g;

		if (i < 16) {
			f = (b & c) | (~b & d);
			g = i;
		} else if (i < 32) {
			f = (d & b) | (~d & c);
			g = (5 * i + 1) % 16;
		} else if (i < 48) {
			f = b ^ c ^ d;
			g = (3 * i + 5) % 16;
		} else {
			f = c ^ (b | ~d);
			g = (7 * i) % 16;
		}
		t = d;
		d = c;
		c = b;
		f = a + f + md5_k[i] + w[g];
		b = b + ((f << md5_r[i]) | (f >> (32 - md5_r[i])));
		a = t;
	}
	m->h[0] += a;
	m->h[1] += b;
	m->h[2] += c;
	m->h[3] += d;
}

static void md5_update(struct md5 *m, const void *data, size_t len)
{
	const uint8_t *p = data;

	m->len += len;
	while (len) {
		size_t k = 64 - m->n;

		if (k > len)
			k = len;
		memcpy(m->buf + m->n, p, k);
		m->n += k;
		p += k;
		len -= k;
		if (m->n == 64) {
			md5_block(m, m->buf);
			m->n = 0;
		}
	}
}

static void md5_hex(struct md5 *m, char out[33])
{
	uint64_t bits = m->len * 8;
	uint8_t pad = 0x80, z = 0, l[8];
	int i;

	md5_update(m, &pad, 1);
	while (m->n != 56)
		md5_update(m, &z, 1);
	for (i = 0; i < 8; i++)
		l[i] = (uint8_t)(bits >> (8 * i));
	md5_update(m, l, 8);
	for (i = 0; i < 16; i++)
		sprintf(out + 2 * i, "%02x", (m->h[i / 4] >> (8 * (i % 4))) & 0xff);
	out[32] = 0;
}

/* ---------------------------------------------------------------- Annex-B access units */

enum codec { C_H264, C_HEVC };

struct au {
	size_t off, len;
};

/* Next start code (00 00 01) at or after @i; returns the offset of the first 00, or @n */
static size_t next_sc(const uint8_t *b, size_t n, size_t i)
{
	for (; i + 3 <= n; i++)
		if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1)
			return i;
	return n;
}

/*
 * Whether the NAL unit whose header starts at @h (after the start code) begins
 * a new access unit given that a picture's slice was seen since the last
 * boundary. H.264: AUD, SPS, PPS, SEI, prefix and the first slice of a
 * picture (first_mb_in_slice == 0: the first slice-header bit is 1). HEVC:
 * VPS, SPS, PPS, AUD, prefix SEI and the first slice segment of a picture
 * (first_slice_segment_in_pic_flag).
 */
static int nal_starts_au(enum codec c, const uint8_t *h, size_t avail, int *is_vcl)
{
	*is_vcl = 0;
	if (c == C_H264) {
		unsigned int t;

		if (avail < 1)
			return 0;
		t = h[0] & 0x1f;
		if (t == 1 || t == 5) {
			*is_vcl = 1;
			return avail >= 2 && (h[1] & 0x80);
		}
		return t == 6 || t == 7 || t == 8 || t == 9 || (t >= 14 && t <= 18);
	} else {
		unsigned int t;

		if (avail < 2)
			return 0;
		t = (h[0] >> 1) & 0x3f;
		if (t <= 31) {
			*is_vcl = 1;
			return avail >= 3 && (h[2] & 0x80);
		}
		return (t >= 32 && t <= 35) || t == 39 || (t >= 41 && t <= 44) || (t >= 48 && t <= 55);
	}
}

/* Split @b into access units; returns the count (0 on error), *out malloc'ed */
static size_t split_aus(enum codec c, const uint8_t *b, size_t n, struct au **out)
{
	size_t cap = 256, cnt = 0, i, start = (size_t)-1;
	struct au *a = malloc(cap * sizeof(*a));
	int seen_vcl = 0;

	if (!a)
		return 0;
	i = next_sc(b, n, 0);
	while (i < n) {
		size_t hdr = i + 3, nal_start = i, nxt, vcl_begin;
		int is_vcl, begins;

		/* a 4-byte start code belongs to this NAL */
		if (nal_start > 0 && b[nal_start - 1] == 0)
			nal_start--;
		nxt = next_sc(b, n, hdr);
		begins = nal_starts_au(c, b + hdr, nxt - hdr, &is_vcl);
		vcl_begin = begins && seen_vcl;
		if (start == (size_t)-1) {
			start = nal_start;
		} else if (vcl_begin) {
			if (cnt == cap) {
				struct au *na = realloc(a, 2 * cap * sizeof(*a));

				if (!na) {
					free(a);
					return 0;
				}
				a = na;
				cap *= 2;
			}
			a[cnt].off = start;
			a[cnt].len = nal_start - start;
			cnt++;
			start = nal_start;
			seen_vcl = 0;
		}
		if (is_vcl)
			seen_vcl = 1;
		i = nxt;
	}
	if (start != (size_t)-1 && seen_vcl) {
		if (cnt == cap) {
			struct au *na = realloc(a, (cap + 1) * sizeof(*a));

			if (!na) {
				free(a);
				return 0;
			}
			a = na;
		}
		a[cnt].off = start;
		a[cnt].len = n - start;
		cnt++;
	}
	*out = a;
	return cnt;
}

/* ---------------------------------------------------------------- parameter sets */

/* Offset in the escaped NAL payload @p (@n bytes) of RBSP byte @k (emulation prevention bytes skipped), or -1 */
static long rbsp_pos(const uint8_t *p, size_t n, size_t k)
{
	size_t i, r = 0;
	int zeros = 0;

	for (i = 0; i < n; i++) {
		if (zeros >= 2 && p[i] == 3) {
			zeros = 0;
			continue;
		}
		if (r == k)
			return (long)i;
		zeros = p[i] == 0 ? zeros + 1 : 0;
		r++;
	}
	return -1;
}

struct ptl {
	unsigned int sps, rewritten, profile, constraint, tier, level;
};

/*
 * Profile, tier and level of the first SPS in @b, and when @new_level is non-zero
 * the level written into every SPS (H.264 level_idc) or VPS and SPS (HEVC
 * general_level_idc). The new value is >= 10, so no start code or emulation
 * prevention pattern appears or disappears. @b must be writable to rewrite.
 */
static void scan_params(enum codec c, uint8_t *b, size_t n, unsigned int new_level, struct ptl *out)
{
	size_t i = next_sc(b, n, 0);

	memset(out, 0, sizeof(*out));
	while (i < n) {
		size_t hdr = i + 3, nxt = next_sc(b, n, hdr), len = nxt - hdr;
		uint8_t *p = b + hdr;
		long lv = -1;

		if (c == C_H264 && len >= 4 && (p[0] & 0x1f) == 7) {
			long pp = rbsp_pos(p + 1, len - 1, 0), pc = rbsp_pos(p + 1, len - 1, 1);

			lv = rbsp_pos(p + 1, len - 1, 2);
			if (lv >= 0 && pp >= 0 && pc >= 0 && !out->sps++) {
				out->profile = p[1 + pp];
				out->constraint = p[1 + pc];
				out->level = p[1 + lv];
			}
			if (lv >= 0)
				lv += 1;
		} else if (c == C_HEVC && len >= 3 && ((p[0] >> 1) & 0x3f) == 33) {
			long pt = rbsp_pos(p + 2, len - 2, 1);

			lv = rbsp_pos(p + 2, len - 2, 12);
			if (lv >= 0 && pt >= 0 && !out->sps++) {
				out->tier = (p[2 + pt] >> 5) & 1;
				out->profile = p[2 + pt] & 0x1f;
				out->level = p[2 + lv];
			}
			if (lv >= 0)
				lv += 2;
		} else if (c == C_HEVC && len >= 3 && ((p[0] >> 1) & 0x3f) == 32) {
			lv = rbsp_pos(p + 2, len - 2, 15);
			if (lv >= 0)
				lv += 2;
		}
		if (new_level && lv >= 0) {
			p[lv] = (uint8_t)new_level;
			out->rewritten++;
		}
		i = nxt;
	}
}

/* "5.2" -> the codec's level code (H.264 level_idc 52, HEVC general_level_idc 156), 0 if out of range */
static unsigned int level_code(enum codec c, const char *s)
{
	double v = strtod(s, NULL);
	unsigned int t = (unsigned int)(v * 10 + 0.5);

	if (t < 10 || t > 62)
		return 0;
	return c == C_H264 ? t : 3 * t;
}

/* ---------------------------------------------------------------- V4L2 */

static volatile sig_atomic_t stop_req;

static void on_sig(int s)
{
	(void)s;
	stop_req = 1;
}

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;

	do
		r = ioctl(fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

static double now_s(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static const char *fourcc(uint32_t f, char s[5])
{
	s[0] = f & 0xff;
	s[1] = (f >> 8) & 0xff;
	s[2] = (f >> 16) & 0xff;
	s[3] = (f >> 24) & 0xff;
	s[4] = 0;
	return s;
}

static int supports(int fd, enum v4l2_buf_type type, uint32_t pix)
{
	struct v4l2_fmtdesc d;

	for (d = (struct v4l2_fmtdesc){ .type = type }; xioctl(fd, VIDIOC_ENUM_FMT, &d) == 0; d.index++)
		if (d.pixelformat == pix)
			return 1;
	return 0;
}

/* The first /dev/videoN that is an M2M MPLANE decoder taking @pix on its OUTPUT queue */
static int find_decoder(uint32_t pix, char *path, size_t pathlen)
{
	struct dirent *e;
	DIR *d = opendir("/dev");
	int found = -1;

	if (!d)
		return -1;
	while ((e = readdir(d)) && found < 0) {
		struct v4l2_capability cap;
		char p[300];
		int fd;

		if (strncmp(e->d_name, "video", 5))
			continue;
		snprintf(p, sizeof(p), "/dev/%s", e->d_name);
		fd = open(p, O_RDWR | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		memset(&cap, 0, sizeof(cap));
		if (xioctl(fd, VIDIOC_QUERYCAP, &cap) == 0 &&
		    ((cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps : cap.capabilities) &
		     V4L2_CAP_VIDEO_M2M_MPLANE) &&
		    supports(fd, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, pix) &&
		    !supports(fd, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, pix)) {
			snprintf(path, pathlen, "%s", p);
			found = fd;
			continue;
		}
		close(fd);
	}
	closedir(d);
	return found;
}

static void list_dev(int fd, const char *path)
{
	static const enum v4l2_buf_type types[] = { V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE,
						    V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };
	struct v4l2_capability cap = { 0 };
	unsigned int t;
	char s[5];

	if (xioctl(fd, VIDIOC_QUERYCAP, &cap)) {
		printf("oqvr-vdec list %s querycap errno=%d\n", path, errno);
		return;
	}
	printf("oqvr-vdec list %s driver=%s card=\"%s\" bus=%s caps=0x%08x device_caps=0x%08x\n", path,
	       (char *)cap.driver, (char *)cap.card, (char *)cap.bus_info, cap.capabilities, cap.device_caps);
	for (t = 0; t < 2; t++) {
		struct v4l2_fmtdesc d = { .type = types[t] };

		for (; xioctl(fd, VIDIOC_ENUM_FMT, &d) == 0; d.index++) {
			struct v4l2_frmsizeenum fs = { .pixel_format = d.pixelformat };

			printf("oqvr-vdec list %s %s %s flags=0x%x \"%s\"", path, t ? "capture" : "output",
			       fourcc(d.pixelformat, s), d.flags, (char *)d.description);
			if (xioctl(fd, VIDIOC_ENUM_FRAMESIZES, &fs) == 0 && fs.type != V4L2_FRMSIZE_TYPE_DISCRETE)
				printf(" size=%ux%u..%ux%u", fs.stepwise.min_width, fs.stepwise.min_height,
				       fs.stepwise.max_width, fs.stepwise.max_height);
			printf("\n");
		}
	}
}

static int list_all(const char *dev)
{
	struct dirent *e;
	DIR *d;

	if (dev) {
		int fd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);

		if (fd < 0) {
			printf("oqvr-vdec list %s open errno=%d\n", dev, errno);
			return 1;
		}
		list_dev(fd, dev);
		close(fd);
		return 0;
	}
	d = opendir("/dev");
	if (!d)
		return 1;
	while ((e = readdir(d))) {
		char p[300];
		int fd;

		if (strncmp(e->d_name, "video", 5))
			continue;
		snprintf(p, sizeof(p), "/dev/%s", e->d_name);
		fd = open(p, O_RDWR | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) {
			printf("oqvr-vdec list %s open errno=%d\n", p, errno);
			continue;
		}
		list_dev(fd, p);
		close(fd);
	}
	closedir(d);
	return 0;
}

struct mbuf {
	void *p;
	size_t len;
	int queued;
};

struct opts {
	const char *dev, *file, *level;
	enum codec codec;
	unsigned int width, height, loops, seconds, frames, rate;
	double fps;
	int md5, expbuf, count;
};

struct dlist {
	double *v;
	size_t n, cap;
};

struct stats {
	unsigned int in_aus, out_frames, empty, late;
	double t0, t_first, t_last, t_q_first, t_q_last;
	uint64_t in_bytes;
	struct dlist lat, sched;
};

static void dl_add(struct dlist *l, double v)
{
	if (l->n == l->cap) {
		size_t nc = l->cap ? 2 * l->cap : 1024;
		double *n = realloc(l->v, nc * sizeof(*n));

		if (!n)
			return;
		l->v = n;
		l->cap = nc;
	}
	l->v[l->n++] = v;
}

static int cmp_d(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;

	return x < y ? -1 : x > y;
}

/* " NAME_ms mean=.. p50=.. p90=.. p99=.. max=.." (sorts @l) */
static void dl_print(const char *name, struct dlist *l)
{
	double sum = 0;
	size_t k;

	if (!l->n)
		return;
	qsort(l->v, l->n, sizeof(*l->v), cmp_d);
	for (k = 0; k < l->n; k++)
		sum += l->v[k];
	printf(" %s_ms mean=%.2f p50=%.2f p90=%.2f p99=%.2f max=%.2f", name, 1e3 * sum / l->n, 1e3 * l->v[l->n / 2],
	       1e3 * l->v[l->n * 9 / 10], 1e3 * l->v[l->n * 99 / 100], 1e3 * l->v[l->n - 1]);
}

static void die_fd(int fd)
{
	if (fd >= 0)
		close(fd);
}

static int decode(const struct opts *o)
{
	uint32_t pix = o->codec == C_H264 ? V4L2_PIX_FMT_H264 : V4L2_PIX_FMT_HEVC;
	struct mbuf ob[MAX_OUT_BUFS] = { 0 }, cb[MAX_CAP_BUFS] = { 0 };
	unsigned int nob = 0, ncb = 0, i, vis_w = 0, vis_h = 0, bpl = 0, cap_h = 0;
	struct v4l2_event_subscription sub;
	struct v4l2_requestbuffers rb;
	struct v4l2_format f;
	struct stats st = { 0 };
	struct md5 md;
	struct au *aus = NULL;
	uint8_t *data = MAP_FAILED, *row = NULL;
	size_t naus, next_au = 0, total_aus;
	double *qtime = NULL, *stime = NULL, t_deadline, frame_period = o->fps > 0 ? 1.0 / o->fps : 0, t_next_feed;
	int fd = -1, rc = 1, cap_on = 0, out_on = 0, stop_sent = 0, done = 0;
	char path[300], s[5], hex[33];
	struct stat sb;
	int ffd;

	ffd = open(o->file, O_RDONLY | O_CLOEXEC);
	if (ffd < 0 || fstat(ffd, &sb) || sb.st_size <= 0) {
		printf("oqvr-vdec error input %s errno=%d\n", o->file, errno);
		die_fd(ffd);
		return 2;
	}
	/* private mapping: a --level rewrite stays in this process (copy on write) */
	data = mmap(NULL, sb.st_size, PROT_READ | (o->level ? PROT_WRITE : 0), MAP_PRIVATE, ffd, 0);
	close(ffd);
	if (data == MAP_FAILED) {
		printf("oqvr-vdec error mmap input errno=%d\n", errno);
		return 2;
	}
	naus = split_aus(o->codec, data, sb.st_size, &aus);
	if (!naus) {
		printf("oqvr-vdec error input: no access units found\n");
		goto out;
	}
	total_aus = naus * o->loops;
	if (o->frames && o->frames < total_aus)
		total_aus = o->frames;
	qtime = calloc(2 * (total_aus + 1), sizeof(*qtime));
	if (!qtime)
		goto out;
	stime = qtime + total_aus + 1;
	printf("oqvr-vdec input %s bytes=%lld aus=%zu loops=%u feeding=%zu codec=%s\n", o->file,
	       (long long)sb.st_size, naus, o->loops, total_aus, o->codec == C_H264 ? "h264" : "hevc");
	{
		/* the stream's bitrate at its frame rate (--rate, else --fps), from the access-unit sizes */
		double r = o->rate ? o->rate : o->fps;
		size_t maxau = 0;

		for (i = 0; i < naus; i++)
			if (aus[i].len > maxau)
				maxau = aus[i].len;
		printf("oqvr-vdec bitstream au_mean=%.0f au_max=%zu bytes", (double)sb.st_size / naus, maxau);
		if (r > 0)
			printf(" bitrate=%.1f Mbit/s at %.0f fps", 8e-6 * sb.st_size / naus * r, r);
		printf("\n");
	}
	{
		unsigned int nl = o->level ? level_code(o->codec, o->level) : 0;
		struct ptl pt;

		scan_params(o->codec, data, sb.st_size, nl, &pt);
		if (o->codec == C_H264)
			printf("oqvr-vdec stream h264 sps=%u profile_idc=%u constraint=0x%02x level_idc=%u (%.1f)\n", pt.sps,
			       pt.profile, pt.constraint, pt.level, pt.level / 10.0);
		else
			printf("oqvr-vdec stream hevc sps=%u profile_idc=%u tier=%s level_idc=%u (%.1f)\n", pt.sps,
			       pt.profile, pt.tier ? "high" : "main", pt.level, pt.level / 30.0);
		if (nl)
			printf("oqvr-vdec level rewritten to %u (%s) in %u parameter sets\n", nl, o->level, pt.rewritten);
	}
	if (o->count) {
		rc = 0;
		goto out;
	}

	if (o->dev) {
		snprintf(path, sizeof(path), "%s", o->dev);
		fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	} else {
		fd = find_decoder(pix, path, sizeof(path));
	}
	if (fd < 0) {
		printf("oqvr-vdec error no decoder node for %s (errno=%d)\n", fourcc(pix, s), errno);
		goto out;
	}
	{
		struct v4l2_capability cap = { 0 };

		xioctl(fd, VIDIOC_QUERYCAP, &cap);
		printf("oqvr-vdec device %s driver=%s card=\"%s\"\n", path, (char *)cap.driver, (char *)cap.card);
	}

	/* OUTPUT (bitstream) queue */
	memset(&f, 0, sizeof(f));
	f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
	f.fmt.pix_mp.pixelformat = pix;
	f.fmt.pix_mp.width = o->width;
	f.fmt.pix_mp.height = o->height;
	f.fmt.pix_mp.num_planes = 1;
	{
		size_t maxau = 0;

		for (i = 0; i < naus; i++)
			if (aus[i].len > maxau)
				maxau = aus[i].len;
		f.fmt.pix_mp.plane_fmt[0].sizeimage = maxau + 4096 > 2u << 20 ? maxau + 4096 : 2u << 20;
	}
	if (xioctl(fd, VIDIOC_S_FMT, &f)) {
		printf("oqvr-vdec error S_FMT output errno=%d\n", errno);
		goto out;
	}
	printf("oqvr-vdec output fmt %s %ux%u sizeimage=%u\n", fourcc(f.fmt.pix_mp.pixelformat, s),
	       f.fmt.pix_mp.width, f.fmt.pix_mp.height, f.fmt.pix_mp.plane_fmt[0].sizeimage);

	if (o->rate) {
		/* the stream's frame rate: the driver sizes the codec clock for it */
		struct v4l2_streamparm sp = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE };

		sp.parm.output.timeperframe.numerator = 1;
		sp.parm.output.timeperframe.denominator = o->rate;
		if (xioctl(fd, VIDIOC_S_PARM, &sp))
			printf("oqvr-vdec warn S_PARM %u fps errno=%d\n", o->rate, errno);
		else
			printf("oqvr-vdec parm %u/%u s per frame\n", sp.parm.output.timeperframe.numerator,
			       sp.parm.output.timeperframe.denominator);
	}

	memset(&sub, 0, sizeof(sub));
	sub.type = V4L2_EVENT_SOURCE_CHANGE;
	if (xioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &sub))
		printf("oqvr-vdec warn subscribe source-change errno=%d\n", errno);
	sub.type = V4L2_EVENT_EOS;
	if (xioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &sub))
		printf("oqvr-vdec warn subscribe eos errno=%d\n", errno);

	memset(&rb, 0, sizeof(rb));
	rb.count = MAX_OUT_BUFS;
	rb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
	rb.memory = V4L2_MEMORY_MMAP;
	if (xioctl(fd, VIDIOC_REQBUFS, &rb) || !rb.count) {
		printf("oqvr-vdec error REQBUFS output errno=%d\n", errno);
		goto out;
	}
	nob = rb.count > MAX_OUT_BUFS ? MAX_OUT_BUFS : rb.count;
	for (i = 0; i < nob; i++) {
		struct v4l2_plane pl[VIDEO_MAX_PLANES] = { 0 };
		struct v4l2_buffer b = { .type = rb.type, .memory = rb.memory, .index = i, .length = 1,
					 .m.planes = pl };

		if (xioctl(fd, VIDIOC_QUERYBUF, &b)) {
			printf("oqvr-vdec error QUERYBUF output errno=%d\n", errno);
			goto out;
		}
		ob[i].len = pl[0].length;
		ob[i].p = mmap(NULL, pl[0].length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, pl[0].m.mem_offset);
		if (ob[i].p == MAP_FAILED) {
			ob[i].p = NULL;
			printf("oqvr-vdec error mmap output errno=%d\n", errno);
			goto out;
		}
	}
	{
		int t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;

		if (xioctl(fd, VIDIOC_STREAMON, &t)) {
			printf("oqvr-vdec error STREAMON output errno=%d\n", errno);
			goto out;
		}
		out_on = 1;
	}
	if (o->md5)
		md5_init(&md);

	st.t0 = now_s();
	t_next_feed = st.t0;
	t_deadline = st.t0 + o->seconds;
	while (!done) {
		struct pollfd pfd = { .fd = fd, .events = POLLIN | POLLOUT | POLLPRI };
		int feed_ok = 1, pr, timeout_ms = 1000;
		double t = now_s();

		if (stop_req || t > t_deadline) {
			printf("oqvr-vdec stop %s after %.1f s\n", stop_req ? "signal" : "time limit", t - st.t0);
			break;
		}
		if (frame_period > 0 && next_au < total_aus && t < t_next_feed) {
			feed_ok = 0;
			timeout_ms = (int)((t_next_feed - t) * 1000) + 1;
		}
		/* feed free OUTPUT buffers (never-queued ones first) */
		for (i = 0; feed_ok && i < nob && next_au < total_aus; i++) {
			struct v4l2_plane pl[VIDEO_MAX_PLANES] = { 0 };
			struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE,
						 .memory = V4L2_MEMORY_MMAP, .index = i, .length = 1,
						 .m.planes = pl };
			const struct au *a = &aus[next_au % naus];

			if (ob[i].queued)
				continue;
			if (a->len > ob[i].len) {
				printf("oqvr-vdec error access unit %zu is %zu bytes, buffer %zu\n", next_au, a->len,
				       ob[i].len);
				goto out;
			}
			memcpy(ob[i].p, data + a->off, a->len);
			pl[0].bytesused = a->len;
			b.timestamp.tv_sec = (next_au + 1) / 1000000;
			b.timestamp.tv_usec = (next_au + 1) % 1000000;
			b.flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
			if (xioctl(fd, VIDIOC_QBUF, &b)) {
				printf("oqvr-vdec error QBUF output %zu errno=%d\n", next_au, errno);
				goto out;
			}
			qtime[next_au + 1] = now_s();
			/* paced: the access unit's due time, as a network stream would deliver it */
			stime[next_au + 1] = frame_period > 0 ? t_next_feed : qtime[next_au + 1];
			if (!st.in_aus)
				st.t_q_first = qtime[next_au + 1];
			st.t_q_last = qtime[next_au + 1];
			st.in_bytes += a->len;
			ob[i].queued = 1;
			next_au++;
			st.in_aus++;
			if (frame_period > 0) {
				t_next_feed += frame_period;
				break;
			}
		}
		if (next_au == total_aus && !stop_sent && cap_on) {
			struct v4l2_decoder_cmd dc = { .cmd = V4L2_DEC_CMD_STOP };

			if (xioctl(fd, VIDIOC_DECODER_CMD, &dc))
				printf("oqvr-vdec warn DECODER_CMD stop errno=%d\n", errno);
			stop_sent = 1;
		}

		pr = poll(&pfd, 1, timeout_ms);
		if (pr < 0 && errno != EINTR) {
			printf("oqvr-vdec error poll errno=%d\n", errno);
			goto out;
		}
		if (!cap_on && now_s() - st.t0 > SRC_CHANGE_S) {
			printf("oqvr-vdec error no source change within %d s\n", SRC_CHANGE_S);
			goto out;
		}
		if (pr <= 0)
			continue;
		/* m2m poll reports POLLERR while a queue has nothing queued: do not spin */
		if ((pfd.revents & POLLERR) && !(pfd.revents & (POLLPRI | POLLIN | POLLOUT)))
			usleep(1000);

		if (pfd.revents & POLLPRI) {
			struct v4l2_event ev;

			while (xioctl(fd, VIDIOC_DQEVENT, &ev) == 0) {
				if (ev.type == V4L2_EVENT_EOS) {
					printf("oqvr-vdec event eos\n");
					continue;
				}
				if (ev.type != V4L2_EVENT_SOURCE_CHANGE)
					continue;
				printf("oqvr-vdec event source-change changes=0x%x at %.3f s\n",
				       ev.u.src_change.changes, now_s() - st.t0);
				if (cap_on) {
					printf("oqvr-vdec error resolution change mid-stream is not handled\n");
					goto out;
				}
				/* CAPTURE (picture) queue */
				memset(&f, 0, sizeof(f));
				f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
				if (xioctl(fd, VIDIOC_G_FMT, &f)) {
					printf("oqvr-vdec error G_FMT capture errno=%d\n", errno);
					goto out;
				}
				if (f.fmt.pix_mp.pixelformat != V4L2_PIX_FMT_NV12) {
					f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
					if (xioctl(fd, VIDIOC_S_FMT, &f) ||
					    f.fmt.pix_mp.pixelformat != V4L2_PIX_FMT_NV12) {
						printf("oqvr-vdec error capture NV12 not accepted errno=%d\n", errno);
						goto out;
					}
				}
				bpl = f.fmt.pix_mp.plane_fmt[0].bytesperline;
				cap_h = f.fmt.pix_mp.height;
				vis_w = f.fmt.pix_mp.width;
				vis_h = f.fmt.pix_mp.height;
				{
					struct v4l2_selection sel = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
								      .target = V4L2_SEL_TGT_COMPOSE };

					if (xioctl(fd, VIDIOC_G_SELECTION, &sel) == 0 && sel.r.width &&
					    sel.r.height) {
						vis_w = sel.r.width;
						vis_h = sel.r.height;
					}
				}
				printf("oqvr-vdec capture fmt %s %ux%u planes=%u bytesperline=%u sizeimage=%u visible=%ux%u\n",
				       fourcc(f.fmt.pix_mp.pixelformat, s), f.fmt.pix_mp.width, f.fmt.pix_mp.height,
				       f.fmt.pix_mp.num_planes, bpl, f.fmt.pix_mp.plane_fmt[0].sizeimage, vis_w,
				       vis_h);
				if (f.fmt.pix_mp.num_planes != 1 || vis_w > bpl || vis_h > cap_h) {
					printf("oqvr-vdec error unexpected capture layout\n");
					goto out;
				}
				{
					struct v4l2_control c = { .id = V4L2_CID_MIN_BUFFERS_FOR_CAPTURE };

					memset(&rb, 0, sizeof(rb));
					rb.count = 4;
					if (xioctl(fd, VIDIOC_G_CTRL, &c) == 0)
						rb.count = c.value + 2;
					if (rb.count > MAX_CAP_BUFS)
						rb.count = MAX_CAP_BUFS;
				}
				rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
				rb.memory = V4L2_MEMORY_MMAP;
				if (xioctl(fd, VIDIOC_REQBUFS, &rb) || !rb.count) {
					printf("oqvr-vdec error REQBUFS capture errno=%d\n", errno);
					goto out;
				}
				ncb = rb.count > MAX_CAP_BUFS ? MAX_CAP_BUFS : rb.count;
				printf("oqvr-vdec capture buffers %u\n", ncb);
				for (i = 0; i < ncb; i++) {
					struct v4l2_plane pl[VIDEO_MAX_PLANES] = { 0 };
					struct v4l2_buffer b = { .type = rb.type, .memory = rb.memory, .index = i,
								 .length = 1, .m.planes = pl };

					if (xioctl(fd, VIDIOC_QUERYBUF, &b)) {
						printf("oqvr-vdec error QUERYBUF capture errno=%d\n", errno);
						goto out;
					}
					cb[i].len = pl[0].length;
					cb[i].p = mmap(NULL, pl[0].length, PROT_READ, MAP_SHARED, fd,
						       pl[0].m.mem_offset);
					if (cb[i].p == MAP_FAILED) {
						cb[i].p = NULL;
						printf("oqvr-vdec error mmap capture errno=%d\n", errno);
						goto out;
					}
					if (o->expbuf) {
						struct v4l2_exportbuffer eb = { .type = rb.type, .index = i,
										.plane = 0,
										.flags = O_RDONLY | O_CLOEXEC };

						if (xioctl(fd, VIDIOC_EXPBUF, &eb)) {
							printf("oqvr-vdec expbuf %u FAIL errno=%d\n", i, errno);
						} else {
							printf("oqvr-vdec expbuf %u ok\n", i);
							close(eb.fd);
						}
					}
					if (xioctl(fd, VIDIOC_QBUF, &b)) {
						printf("oqvr-vdec error QBUF capture errno=%d\n", errno);
						goto out;
					}
					cb[i].queued = 1;
				}
				free(row);
				row = malloc(bpl);
				if (!row)
					goto out;
				{
					int tt = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;

					if (xioctl(fd, VIDIOC_STREAMON, &tt)) {
						printf("oqvr-vdec error STREAMON capture errno=%d\n", errno);
						goto out;
					}
					cap_on = 1;
				}
			}
		}

		/* reclaim OUTPUT buffers */
		for (;;) {
			struct v4l2_plane pl[VIDEO_MAX_PLANES] = { 0 };
			struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE,
						 .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = pl };

			if (xioctl(fd, VIDIOC_DQBUF, &b))
				break;
			if (b.index < nob)
				ob[b.index].queued = 0;
		}

		/* decoded pictures */
		while (cap_on) {
			struct v4l2_plane pl[VIDEO_MAX_PLANES] = { 0 };
			struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE,
						 .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = pl };
			size_t idx;
			double t2;

			if (xioctl(fd, VIDIOC_DQBUF, &b)) {
				if (errno == EPIPE)
					done = 1;
				break;
			}
			t2 = now_s();
			if (b.index >= ncb)
				break;
			cb[b.index].queued = 0;
			if (pl[0].bytesused == 0 || (b.flags & V4L2_BUF_FLAG_ERROR)) {
				st.empty++;
			} else {
				idx = (size_t)b.timestamp.tv_sec * 1000000 + b.timestamp.tv_usec;
				if (!st.out_frames)
					st.t_first = t2;
				st.t_last = t2;
				st.out_frames++;
				if (idx >= 1 && idx <= total_aus && qtime[idx] > 0) {
					dl_add(&st.lat, t2 - qtime[idx]);
					if (frame_period > 0) {
						dl_add(&st.sched, t2 - stime[idx]);
						if (t2 - stime[idx] > frame_period)
							st.late++;
					}
				}
				if (o->md5) {
					const uint8_t *y = cb[b.index].p, *uv = y + (size_t)bpl * cap_h;
					unsigned int r, uvw = (vis_w + 1) & ~1u;

					for (r = 0; r < vis_h; r++)
						md5_update(&md, y + (size_t)r * bpl, vis_w);
					for (r = 0; r < (vis_h + 1) / 2; r++)
						md5_update(&md, uv + (size_t)r * bpl, uvw);
				}
			}
			if (b.flags & V4L2_BUF_FLAG_LAST) {
				done = 1;
				break;
			}
			pl[0].bytesused = 0;
			if (xioctl(fd, VIDIOC_QBUF, &b)) {
				printf("oqvr-vdec error re-QBUF capture errno=%d\n", errno);
				goto out;
			}
			cb[b.index].queued = 1;
		}
	}

	{
		double el = (st.out_frames > 1 ? st.t_last - st.t_first : 0);

		printf("oqvr-vdec result fed=%u decoded=%u empty=%u wall=%.3f s fps=%.2f",
		       st.in_aus, st.out_frames, st.empty, now_s() - st.t0,
		       el > 0 ? (st.out_frames - 1) / el : 0.0);
		/* the fed bitrate over the feeding span (n access units span n-1 intervals) */
		if (st.in_aus > 1 && st.t_q_last > st.t_q_first)
			printf(" in_mbps=%.1f", 8e-6 * st.in_bytes * (st.in_aus - 1) / st.in_aus /
						(st.t_q_last - st.t_q_first));
		/* latency: queued -> dequeued; due: the paced due time -> dequeued, late = due latency over one period */
		dl_print("latency", &st.lat);
		if (frame_period > 0) {
			printf(" late=%u period_ms=%.2f", st.late, 1e3 * frame_period);
			dl_print("due", &st.sched);
		}
		printf("\n");
	}
	if (o->md5) {
		md5_hex(&md, hex);
		printf("oqvr-vdec md5 %s frames=%u visible=%ux%u nv12\n", hex, st.out_frames, vis_w, vis_h);
	}
	rc = st.out_frames > 0 ? 0 : 1;
	if (st.out_frames != st.in_aus)
		printf("oqvr-vdec note decoded %u of %u fed access units\n", st.out_frames, st.in_aus);

out:
	if (fd >= 0) {
		int t;

		if (cap_on) {
			t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
			xioctl(fd, VIDIOC_STREAMOFF, &t);
		}
		if (out_on) {
			t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
			xioctl(fd, VIDIOC_STREAMOFF, &t);
		}
		for (i = 0; i < MAX_CAP_BUFS; i++)
			if (cb[i].p)
				munmap(cb[i].p, cb[i].len);
		for (i = 0; i < MAX_OUT_BUFS; i++)
			if (ob[i].p)
				munmap(ob[i].p, ob[i].len);
		memset(&rb, 0, sizeof(rb));
		rb.memory = V4L2_MEMORY_MMAP;
		rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
		if (ncb)
			xioctl(fd, VIDIOC_REQBUFS, &rb);
		rb.count = 0;
		rb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
		if (nob)
			xioctl(fd, VIDIOC_REQBUFS, &rb);
		close(fd);
	}
	free(row);
	free(qtime);
	free(st.lat.v);
	free(st.sched.v);
	free(aus);
	if (data != MAP_FAILED)
		munmap(data, sb.st_size);
	printf("oqvr-vdec exit %d\n", rc);
	return rc;
}

/* ---------------------------------------------------------------- selftest */

static int selftest(void)
{
	static const struct {
		const char *in, *md5;
	} v[] = {
		{ "", "d41d8cd98f00b204e9800998ecf8427e" },
		{ "abc", "900150983cd24fb0d6963f7d28e17f72" },
		{ "12345678901234567890123456789012345678901234567890123456789012345678901234567890",
		  "57edf4a22be3c955ac49da2e2107b67a" },
	};
	/* SPS PPS IDR(first_mb 0) slice(first_mb!=0) | AUD slice(first_mb 0) | slice(first_mb 0) */
	static const uint8_t h264[] = {
		0, 0, 0, 1, 0x67, 1, 2, 0, 0, 1, 0x68, 3, 0, 0, 1, 0x65, 0x88, 9, 0, 0, 1, 0x65, 0x40, 9,
		0, 0, 0, 1, 0x09, 0xf0, 0, 0, 1, 0x41, 0x9a, 7,
		0, 0, 1, 0x41, 0x9b, 8,
	};
	/* VPS SPS PPS IDR(first) IDR(not first) | slice(first) */
	static const uint8_t hevc[] = {
		0, 0, 0, 1, 0x40, 1, 5, 0, 0, 1, 0x42, 1, 6, 0, 0, 1, 0x44, 1, 7,
		0, 0, 1, 0x26, 1, 0xaf, 1, 0, 0, 1, 0x26, 1, 0x2f, 2,
		0, 0, 1, 0x02, 1, 0xd0, 3,
	};
	struct au *a = NULL;
	size_t n, k;
	int fail = 0;

	for (k = 0; k < sizeof(v) / sizeof(v[0]); k++) {
		struct md5 m;
		char h[33];

		md5_init(&m);
		md5_update(&m, v[k].in, strlen(v[k].in));
		md5_hex(&m, h);
		if (strcmp(h, v[k].md5)) {
			printf("oqvr-vdec selftest md5 %zu FAIL %s\n", k, h);
			fail = 1;
		}
	}
	n = split_aus(C_H264, h264, sizeof(h264), &a);
	if (n != 3 || a[0].off != 0 || a[0].len != 24 || a[1].off != 24 || a[1].len != 12 || a[2].off != 36 ||
	    a[2].len != 6) {
		printf("oqvr-vdec selftest h264 split FAIL n=%zu\n", n);
		fail = 1;
	}
	free(a);
	n = split_aus(C_HEVC, hevc, sizeof(hevc), &a);
	if (n != 2 || a[0].off != 0 || a[0].len != 33 || a[1].off != 33 || a[1].len != 7) {
		printf("oqvr-vdec selftest hevc split FAIL n=%zu\n", n);
		fail = 1;
	}
	free(a);
	{
		/* SPS High 4.0 | SPS with an emulation prevention byte before level_idc 30 */
		uint8_t s[] = { 0, 0, 0, 1, 0x67, 0x64, 0x00, 0x28, 0xac, 0, 0, 1, 0x67, 0x00, 0x00, 0x03, 0x1e, 0x80 };
		struct ptl pt;

		scan_params(C_H264, s, sizeof(s), 0, &pt);
		if (pt.sps != 2 || pt.profile != 100 || pt.constraint != 0 || pt.level != 40 || pt.rewritten) {
			printf("oqvr-vdec selftest h264 sps FAIL\n");
			fail = 1;
		}
		scan_params(C_H264, s, sizeof(s), level_code(C_H264, "5.2"), &pt);
		if (pt.rewritten != 2 || s[7] != 52 || s[16] != 52 || s[15] != 3 || s[8] != 0xac) {
			printf("oqvr-vdec selftest h264 level FAIL\n");
			fail = 1;
		}
	}
	{
		/* VPS and SPS, Main, high tier, level 6.0 (180), escaped flag bytes before the level */
		uint8_t s[] = {
			0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x0c, 0x01, 0xff, 0xff, 0x21, 0x60, 0x00, 0x00, 0x03, 0x00,
			0x90, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0xb4, 0x80, 0x00, 0x00, 0x01, 0x42, 0x01, 0x01,
			0x21, 0x60, 0x00, 0x00, 0x03, 0x00, 0x90, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0xb4, 0x80,
		};
		uint8_t ref[sizeof(s)];
		struct ptl pt;
		size_t k, diff = 0;

		memcpy(ref, s, sizeof(s));
		scan_params(C_HEVC, s, sizeof(s), 0, &pt);
		if (pt.sps != 1 || pt.profile != 1 || pt.tier != 1 || pt.level != 180) {
			printf("oqvr-vdec selftest hevc sps FAIL\n");
			fail = 1;
		}
		scan_params(C_HEVC, s, sizeof(s), level_code(C_HEVC, "5.1"), &pt);
		for (k = 0; k < sizeof(s); k++)
			diff += s[k] != ref[k];
		if (pt.rewritten != 2 || diff != 2 || s[24] != 153 || s[46] != 153 || level_code(C_HEVC, "6.3") ||
		    level_code(C_H264, "0.5")) {
			printf("oqvr-vdec selftest hevc level FAIL\n");
			fail = 1;
		}
	}
	printf("oqvr-vdec selftest %s\n", fail ? "FAIL" : "ok");
	return fail;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: oqvr-vdec [options] FILE        decode an Annex-B H.264/HEVC file\n"
		"       oqvr-vdec --list [-d DEV]       the video nodes and their formats\n"
		"       oqvr-vdec --selftest\n"
		"  -d DEV        decoder node (default: the first M2M decoder that takes the codec)\n"
		"  -c h264|hevc  codec (default: from the file name, .265/.hevc -> hevc, else h264)\n"
		"  -W W -H H     coded size hint for the OUTPUT format (default 1920x1080)\n"
		"  --fps F       feed at F access units per second (default: as fast as the decoder takes them); also\n"
		"                reports the latency from each unit's due time and how many exceed one period\n"
		"  --rate R      tell the decoder the stream's frame rate (VIDIOC_S_PARM 1/R, 1..240; default: not set)\n"
		"  --loops N     feed the file N times (1..%d, default 1)\n"
		"  --frames N    stop feeding after N access units\n"
		"  --level L     write level L (1.0..6.2) into every SPS (H.264) or VPS and SPS (HEVC) before feeding,\n"
		"                in this process's private copy of the file\n"
		"  --seconds S   stop after S seconds (1..%d, default %d)\n"
		"  --md5         MD5 of the visible NV12 pictures (Y rows, then UV rows)\n"
		"  --expbuf      export every capture buffer as a DMA-buf once (VIDIOC_EXPBUF) and report\n"
		"  --count       only split the file into access units and print the count (no device)\n",
		MAX_LOOPS, MAX_SECONDS, DEF_SECONDS);
}

int main(int argc, char **argv)
{
	static const struct option lo[] = {
		{ "list", no_argument, NULL, 'l' },	  { "selftest", no_argument, NULL, 'T' },
		{ "fps", required_argument, NULL, 'f' },  { "loops", required_argument, NULL, 'L' },
		{ "frames", required_argument, NULL, 'N' }, { "seconds", required_argument, NULL, 'S' },
		{ "md5", no_argument, NULL, 'M' },	  { "expbuf", no_argument, NULL, 'E' },
		{ "count", no_argument, NULL, 'C' },	  { "rate", required_argument, NULL, 'R' },
		{ "level", required_argument, NULL, 'V' }, { "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	struct opts o = { .width = 1920, .height = 1080, .loops = 1, .seconds = DEF_SECONDS };
	int c, list = 0, codec_set = 0;
	struct sigaction sa = { .sa_handler = on_sig };

	setvbuf(stdout, NULL, _IOLBF, 0);
	while ((c = getopt_long(argc, argv, "d:c:W:H:h", lo, NULL)) != -1) {
		switch (c) {
		case 'd':
			o.dev = optarg;
			break;
		case 'c':
			if (!strcmp(optarg, "h264"))
				o.codec = C_H264;
			else if (!strcmp(optarg, "hevc") || !strcmp(optarg, "h265"))
				o.codec = C_HEVC;
			else {
				usage();
				return 2;
			}
			codec_set = 1;
			break;
		case 'W':
			o.width = strtoul(optarg, NULL, 0);
			break;
		case 'H':
			o.height = strtoul(optarg, NULL, 0);
			break;
		case 'f':
			o.fps = strtod(optarg, NULL);
			break;
		case 'L':
			o.loops = strtoul(optarg, NULL, 0);
			break;
		case 'N':
			o.frames = strtoul(optarg, NULL, 0);
			break;
		case 'S':
			o.seconds = strtoul(optarg, NULL, 0);
			break;
		case 'M':
			o.md5 = 1;
			break;
		case 'E':
			o.expbuf = 1;
			break;
		case 'C':
			o.count = 1;
			break;
		case 'R':
			o.rate = strtoul(optarg, NULL, 0);
			break;
		case 'V':
			o.level = optarg;
			break;
		case 'l':
			list = 1;
			break;
		case 'T':
			return selftest();
		default:
			usage();
			return 2;
		}
	}
	if (list)
		return list_all(o.dev);
	if (optind != argc - 1 || o.loops < 1 || o.loops > MAX_LOOPS || o.seconds < 1 ||
	    o.seconds > MAX_SECONDS || o.width > 8192 || o.height > 8192 || o.fps < 0 || o.fps > 1000 ||
	    o.rate > 240) {
		usage();
		return 2;
	}
	o.file = argv[optind];
	if (!codec_set) {
		const char *dot = strrchr(o.file, '.');

		o.codec = dot && (!strcmp(dot, ".265") || !strcmp(dot, ".hevc") || !strcmp(dot, ".h265")) ?
				  C_HEVC : C_H264;
	}
	if (o.level && !level_code(o.codec, o.level)) {
		usage();
		return 2;
	}
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	return decode(&o);
}
