// SPDX-License-Identifier: GPL-2.0
/*
 * The decoder's picture sizes, from the kernel's own functions (run.sh). A client allocates a compressed picture by its
 * four planes alone, so the size and pitch it is given, the size the firmware is told and the last check of a buffer
 * have to agree on that; the decoder's own reference pictures keep their padding.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32;
typedef uint64_t u64;
#define SZ_4K 4096
#define SZ_8K 8192
#define SZ_16K 16384
#define SZ_8M 0x800000
#define ALIGN(x, a) (((x) + (a) - 1) / (a) * (a))
#define DIV_ROUND_UP(x, a) (((x) + (a) - 1) / (a))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define clamp(x, l, h) min(max(x, l), h)
#define clamp_t(t, x, l, h) clamp((t)(x), (t)(l), (t)(h))
#define do_div(n, d) ((n) /= (d))
#define NSEC_PER_USEC 1000
#define dev_err_ratelimited(dev, ...) ((void)(dev))

enum { V4L2_PIX_FMT_NV12 = 1, V4L2_PIX_FMT_NV21, V4L2_PIX_FMT_QC08C, V4L2_PIX_FMT_QC10C, V4L2_PIX_FMT_P010,
       V4L2_PIX_FMT_MPEG, V4L2_PIX_FMT_H264, V4L2_PIX_FMT_H264_NO_SC, V4L2_PIX_FMT_H264_MVC, V4L2_PIX_FMT_H263,
       V4L2_PIX_FMT_MPEG1, V4L2_PIX_FMT_MPEG2, V4L2_PIX_FMT_MPEG4, V4L2_PIX_FMT_XVID, V4L2_PIX_FMT_VC1_ANNEX_G,
       V4L2_PIX_FMT_VC1_ANNEX_L, V4L2_PIX_FMT_VP8, V4L2_PIX_FMT_VP9, V4L2_PIX_FMT_HEVC };
enum { V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE = 9, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE };
enum { V4L2_FIELD_ANY, V4L2_FIELD_NONE };
enum { VIDC_SESSION_TYPE_ENC = 1, VIDC_SESSION_TYPE_DEC };
enum vdec_state { VENUS_DEC_STATE_STOPPED, VENUS_DEC_STATE_SEEK, VENUS_DEC_STATE_DECODING, VENUS_DEC_STATE_DRAIN };
enum hfi_version { HFI_VERSION_1XX, HFI_VERSION_3XX, HFI_VERSION_4XX, HFI_VERSION_6XX };
#define V4L2_BUF_FLAG_LAST 1
#define HFI_BUFFERFLAG_EOS 1
#define HFI_BUFFER_INPUT 1
#define HFI_PROPERTY_PARAM_VDEC_CONTINUE_DATA_TRANSFER 0
#define IS_V3(c) ((c)->res->hfi_version == HFI_VERSION_3XX)
#define IS_V4(c) ((c)->res->hfi_version == HFI_VERSION_4XX)
#define IS_V6(c) ((c)->res->hfi_version == HFI_VERSION_6XX)

struct venus_resources { enum hfi_version hfi_version; };
struct venus_core { void *dev, *dev_dec; const struct venus_resources *res; };
struct venus_format { u32 pixfmt; unsigned int num_planes; };
struct venus_inst {
	struct venus_core *core;
	const struct venus_format *fmt_cap;
	u32 width, height, session_type;
	unsigned int output_buf_size, output2_buf_size, conf_opb_size, pic_struct, num_input_bufs, sequence_cap;
	unsigned int streamon_out, streamon_cap;
	enum vdec_state codec_state;
	bool reconfig, next_buf_last, drain_active;
	u32 dpb_buftype, dpb_fmt, opb_buftype, opb_fmt;
};
struct v4l2_plane_pix_format { u32 sizeimage, bytesperline; unsigned short reserved[6]; };
struct v4l2_pix_format_mplane {
	u32 width, height, pixelformat, field, num_planes, flags;
	struct v4l2_plane_pix_format plane_fmt[1];
	unsigned char reserved[7];
};
struct v4l2_format { u32 type; struct { struct v4l2_pix_format_mplane pix_mp; } fmt; };
struct vb2_buffer { unsigned int type, index; u64 timestamp; struct { u32 data_offset; } planes[1]; };
struct vb2_v4l2_buffer { struct vb2_buffer vb2_buf; u32 flags; };
struct venus_buffer { struct vb2_v4l2_buffer vb; u32 size; u64 dma_addr; };
struct hfi_frame_data { u32 buffer_type; u64 device_addr; u64 timestamp; u32 flags, offset, alloc_len, filled_len, clnt_data; };
struct hfi_enable { u32 enable; };
struct hfi_buffer_requirements { u32 size; };

static const struct venus_format fmts[] = { { V4L2_PIX_FMT_NV12, 1 }, { V4L2_PIX_FMT_QC08C, 1 }, { V4L2_PIX_FMT_QC10C, 1 },
					    { V4L2_PIX_FMT_P010, 1 }, { V4L2_PIX_FMT_HEVC, 1 } };
static int handed;			/* times the client's buffers went to the firmware */
static u32 told[8], sent;		/* the size the firmware is told for an output, of a buffer sent to it */

#define to_venus_buffer(v) ((struct venus_buffer *)(v))
#define vb2_get_plane_payload(vb, p) 1
#define frame_width_min(i) 128u
#define frame_width_max(i) 8192u
#define frame_height_min(i) 128u
#define frame_height_max(i) 8192u
#define put_ts_metadata(i, v) ((void)0)
#define venus_pm_load_scale(i) ((void)0)
#define venus_helper_set_work_mode(i) 0
#define hfi_session_set_property(i, t, d) ((void)(t), (void)(d), 0)
#define venus_helper_set_raw_format(i, f, t) 0
#define venus_helper_set_format_constraints(i) 0
#define venus_helper_set_multistream(i, a, b) 0
#define venus_helper_set_output_resolution(i, w, h, t) 0
#define venus_helper_set_dyn_bufmode(i) 0
#define VB2_MAX_FRAME 64
#define venus_helper_set_num_bufs(i, a, b, c) 0
#define venus_helper_intbufs_realloc(i) 0
#define venus_helper_alloc_dpb_bufs(i) 0
#define venus_helper_free_dpb_bufs(i) ((void)0)
#define hfi_session_continue(i) 0

static const struct venus_format *find_format(struct venus_inst *inst, u32 pixfmt, u32 type)
{
	for (unsigned int i = 0; i < sizeof(fmts) / sizeof(*fmts); i++)
		if (fmts[i].pixfmt == pixfmt)
			return &fmts[i];
	return NULL;
}

static int venus_helper_queue_dpb_bufs(struct venus_inst *inst) { return 0; }
static int venus_helper_process_initial_cap_bufs(struct venus_inst *inst) { handed++; return 0; }
static int hfi_session_process_buf(struct venus_inst *inst, struct hfi_frame_data *f) { sent = f->alloc_len; return 0; }
static int venus_helper_set_bufsize(struct venus_inst *inst, u32 size, u32 type) { told[type] = size; return 0; }
static int venus_helper_get_bufreq(struct venus_inst *inst, u32 type, struct hfi_buffer_requirements *r) { r->size = 0; return 0; }
static int venus_helper_get_out_fmts(struct venus_inst *inst, u32 v4l2_fmt, u32 *out, u32 *out2, bool ubwc);

#include "code.h"

/* the split every compressed or 10-bit stream uses: reference pictures on OUTPUT, the client's on OUTPUT2 */
static int venus_helper_get_out_fmts(struct venus_inst *inst, u32 v4l2_fmt, u32 *out, u32 *out2, bool ubwc)
{
	*out2 = to_hfi_raw_fmt(v4l2_fmt);
	*out = v4l2_fmt == V4L2_PIX_FMT_QC10C || v4l2_fmt == V4L2_PIX_FMT_P010 ? HFI_COLOR_FORMAT_YUV420_TP10_UBWC :
	       HFI_COLOR_FORMAT_NV12_UBWC;
	return 0;
}

struct sizes { u32 pitch, image, opb, dpb; };

static struct venus_resources res;
static struct venus_core core = { .res = &res };
static struct venus_inst inst = { .core = &core, .session_type = VIDC_SESSION_TYPE_DEC };

static struct sizes sizes(enum hfi_version v, u32 pixfmt, u32 w, u32 h, bool interlaced)
{
	struct v4l2_format f = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };

	res.hfi_version = v;
	inst.pic_struct = interlaced ? HFI_INTERLACE_FRAME_PROGRESSIVE + 1 : HFI_INTERLACE_FRAME_PROGRESSIVE;
	f.fmt.pix_mp.width = w;
	f.fmt.pix_mp.height = h;
	f.fmt.pix_mp.pixelformat = pixfmt;
	inst.fmt_cap = vdec_try_fmt_common(&inst, &f);
	inst.width = f.fmt.pix_mp.width;
	inst.height = f.fmt.pix_mp.height;
	memset(told, 0, sizeof(told));
	if (vdec_output_conf(&inst))
		exit(1);
	return (struct sizes){ f.fmt.pix_mp.plane_fmt[0].bytesperline, f.fmt.pix_mp.plane_fmt[0].sizeimage,
			       told[inst.opb_buftype], told[inst.dpb_buftype] };
}

static int send(u32 size)
{
	struct venus_buffer b = { .vb.vb2_buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .size = size };

	sent = 0;
	return session_process_buf(&inst, &b.vb);
}

/* STREAMON on CAPTURE with buffers for w x h, after the firmware was configured for 1088x4352; 0 if they were handed over */
static int restart(u32 pixfmt, u32 w, u32 h, enum vdec_state state, bool output_on, bool reconfig)
{
	sizes(HFI_VERSION_6XX, pixfmt, 1088, 4352, false);
	inst.width = w;
	inst.height = h;
	inst.output_buf_size = inst.output2_buf_size = vdec_get_capture_size(&inst, pixfmt, w, h);
	inst.codec_state = state;
	inst.streamon_out = output_on;
	inst.reconfig = reconfig;
	handed = 0;
	return vdec_start_capture(&inst) ?: (output_on && !handed);
}

static int n, bad;
static void ok(bool good, const char *what)
{
	printf("%s %d - %s\n", good ? "ok" : "not ok", ++n, what);
	bad += !good;
}

int main(int argc, char **argv)
{
	static const struct { u32 w, h, pitch, size; } want[] = {	/* COLOR_FMT_NV12_BPP10_UBWC of the vendor's header */
		{ 1088, 4352, 1536, 10133504 }, { 1920, 1088, 2560, 4210688 },
		{ 1920, 1920, 2560, 7421952 }, { 4096, 2176, 5632, 18489344 },
	};
	bool same = true, planes = true, tail = true, others = true, small = true, kept = true, anew = true;
	struct sizes s, i, o;

	for (int a = 1; a + 1 < argc; a += 2)
		for (int v = HFI_VERSION_4XX; v <= HFI_VERSION_6XX; v++)
			for (int l = 0; l < 2; l++)
				for (int f = 0; f < 4; f++) {
					s = sizes(v, fmts[f].pixfmt, atoi(argv[a]), atoi(argv[a + 1]), l);
					printf("%sx%s hfi%d %s %s pitch %u sizeimage %u firmware %u reference %u\n", argv[a],
					       argv[a + 1], v == HFI_VERSION_6XX ? 6 : 4, l ? "interlaced" : "progressive",
					       (const char *[]){ "NV12", "QC08C", "QC10C", "P010" }[f], s.pitch, s.image, s.opb, s.dpb);
				}
	if (argc > 1)
		return 0;

	for (unsigned int k = 0; k < sizeof(want) / sizeof(*want); k++) {
		s = sizes(HFI_VERSION_6XX, V4L2_PIX_FMT_QC10C, want[k].w, want[k].h, false);
		same &= s.pitch == want[k].pitch && s.image == want[k].size && s.opb == want[k].size;
	}
	ok(same, "QC10C has the vendor's pitch and size");

	for (u32 w = 128; w <= 8192; w += 2)
		for (u32 h = 128; h <= 4608; h += w % 64 ? 1120 : 32) {
			s = sizes(HFI_VERSION_6XX, V4L2_PIX_FMT_QC10C, w, h, false);
			/* luma and chroma lines of that pitch, and their metadata, are inside the size */
			planes &= s.image == s.opb && s.pitch >= DIV_ROUND_UP(w, 48) * 64 && s.pitch % 256 == 0 &&
				  s.image > s.pitch * (ALIGN(h, 16) + ALIGN(h / 2, 16));
			tail &= s.dpb >= s.image + s.pitch * 48;
			i = sizes(HFI_VERSION_6XX, V4L2_PIX_FMT_QC10C, w, h, true);
			o = sizes(HFI_VERSION_4XX, V4L2_PIX_FMT_QC10C, w, h, false);
			others &= i.image == s.dpb && i.opb == s.dpb && o.image == s.dpb && o.opb == s.dpb;
		}
	ok(planes, "at every size userspace and the firmware get the same number, and the lines fit in it");
	ok(tail, "the reference pictures keep their padding");
	ok(others, "interlaced content and other generations keep it too");

	s = sizes(HFI_VERSION_6XX, V4L2_PIX_FMT_QC10C, 1088, 4352, false);
	ok(!send(s.opb) && sent == s.opb, "a QC10C buffer of the size goes to the firmware");
	ok(send(s.opb - 1) == -EINVAL && !sent, "a smaller one does not");

	for (unsigned int k = 0; k < 4; k++) {
		u32 f = fmts[k].pixfmt;

		small &= restart(f, 640, 480, VENUS_DEC_STATE_DECODING, true, false) == -EINVAL && !handed;
		small &= restart(f, 640, 480, VENUS_DEC_STATE_SEEK, false, false) == -EINVAL && !handed;
		kept &= !restart(f, 1088, 4352, VENUS_DEC_STATE_DECODING, true, false);
		kept &= !restart(f, 1088, 4352, VENUS_DEC_STATE_SEEK, false, false);
		anew &= !restart(f, 640, 480, VENUS_DEC_STATE_DECODING, true, true) &&
			told[inst.opb_buftype] == vdec_get_capture_size(&inst, f, 640, 480);
		anew &= !restart(f, 640, 480, VENUS_DEC_STATE_STOPPED, true, false) &&
			told[inst.opb_buftype] == vdec_get_capture_size(&inst, f, 640, 480);
	}
	ok(small, "after a seek, buffers for a smaller picture than the firmware has are refused");
	ok(kept, "buffers for the same picture are not");
	ok(anew, "nor smaller ones where the firmware is configured anew");
	printf("%d of %d\n", n - bad, n);
	return bad != 0;
}
