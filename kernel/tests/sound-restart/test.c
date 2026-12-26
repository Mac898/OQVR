// SPDX-License-Identifier: GPL-2.0
/*
 * A playing stream started again, as ALSA does after an underrun, against a simulated audio DSP. The functions under
 * test are the kernel's own (run.sh); what the DSP answers is queued and handed over when the driver waits, all of it
 * before the waiter looks, as when the waiter is slow to run.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

typedef uint32_t u32;
typedef uint64_t phys_addr_t;
#define __packed __attribute__((packed))
#define BIT(n) (1u << (n))
#define GENMASK(h, l) (((~0u) >> (31 - (h))) & ((~0u) << (l)))
#define HZ 250
#define APR_BASIC_RSP_RESULT 0x000110E8
#define lower_32_bits(x) ((u32)(x))
#define upper_32_bits(x) ((u32)((x) >> 32))
#include "defs.h"

enum { SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STREAM_CAPTURE };
enum { CMD_CLOSE = 4, FORMAT_LINEAR_PCM = 0, LEGACY_PCM_MODE = 0 };
enum stream_state { Q6ASM_STREAM_IDLE, Q6ASM_STREAM_STOPPED, Q6ASM_STREAM_RUNNING };

static int fails, elapsed;
static bool verbose_log = true;
#define dev_err(d, ...) ((void)(d), verbose_log ? printf("  log: " __VA_ARGS__) : 0)
#define dev_warn dev_err
#define dev_info dev_err

typedef int spinlock_t;
struct mutex { int held; };
struct kref { int n; };
#define mutex_lock(m) ((m)->held++)
#define mutex_unlock(m) ((m)->held--)
#define spin_lock_irqsave(l, f) ((void)(l), (void)(f = 0))
#define spin_unlock_irqrestore(l, f) ((void)(l), (void)(f))
#define kref_put(k, rel) ((k)->n--)
#define wake_up(w) ((void)(w))

struct device { void *drvdata; };
#define dev_get_drvdata(d) ((d)->drvdata)
struct apr_device { struct device dev; };
struct apr_hdr { uint16_t hdr_field, pkt_size, dest_port; uint32_t token, opcode; };
struct apr_pkt { struct apr_hdr hdr; };
struct apr_resp_pkt { struct apr_hdr hdr; void *payload; int payload_size; };
struct aprv2_ibasic_rsp_result_t { uint32_t opcode, status; };
struct asm_data_cmd_read_v2_done { u32 status, buf_addr_lsw, buf_addr_msw; };
struct audio_buffer { phys_addr_t phys; uint32_t size; };
struct audio_port_data { struct audio_buffer *buf; uint32_t num_periods, dsp_buf; };
struct q6asm { int unused; };
typedef void (*q6asm_cb)(uint32_t opcode, uint32_t token, void *payload, void *priv);
struct audio_client {
	int session;
	q6asm_cb cb;
	void *priv;
	uint32_t io_mode;
	struct apr_device *adev;
	struct mutex cmd_lock;
	spinlock_t lock;
	struct kref refcount;
	struct audio_port_data port[2];
	int cmd_wait;
	struct aprv2_ibasic_rsp_result_t result;
	struct device *dev;
};
struct snd_pcm_runtime { void *private_data; int rate, channels, periods; };
struct snd_pcm_substream { int stream; struct snd_pcm_runtime *runtime; };
struct snd_soc_dai_link { int id; };
struct snd_soc_pcm_runtime { struct snd_soc_dai_link *dai_link; };
struct snd_soc_component { struct device *dev; };
struct q6asm_dai_data { int unused; };
struct q6asm_dai_rtd {
	struct snd_pcm_substream *substream;
	phys_addr_t phys;
	unsigned int pcm_size, pcm_count, pcm_irq_pos, periods;
	uint16_t bits_per_sample;
	struct audio_client *audio_client;
	uint32_t stream_id;
	uint16_t session_id;
	enum stream_state state;
};

/* The DSP: one stream, a queue of what it has answered. */
static struct {
	bool open, lose_close_answer;
	int held;	/* buffers it has not handed back */
	int opens;
	int last;	/* the period buffer last sent to it */
	struct { uint32_t opcode, a, b; } q[32];
	int n;
} dsp;
static struct apr_device adev;
static struct audio_client client;
static struct q6asm asm_;
static struct snd_soc_dai_link link_;
static struct snd_soc_pcm_runtime rtd_ = { &link_ };

static void answer(uint32_t opcode, uint32_t a, uint32_t b)
{
	dsp.q[dsp.n].opcode = opcode;
	dsp.q[dsp.n].a = a;
	dsp.q[dsp.n++].b = b;
}

static int apr_send_pkt(struct apr_device *a, struct apr_pkt *pkt)
{
	if (pkt->hdr.opcode != ASM_STREAM_CMD_CLOSE)
		return -EINVAL;
	if (!dsp.open) {
		answer(APR_BASIC_RSP_RESULT, ASM_STREAM_CMD_CLOSE, 1);
		return 0;
	}
	for (; dsp.held; dsp.held--)
		answer(ASM_DATA_EVENT_WRITE_DONE_V2, lower_32_bits(client.port[0].buf[0].phys), 0);
	dsp.open = false;
	if (!dsp.lose_close_answer)
		answer(APR_BASIC_RSP_RESULT, ASM_STREAM_CMD_CLOSE, 0);
	dsp.lose_close_answer = false;
	return 0;
}

static int q6asm_write_async(struct audio_client *ac, uint32_t id, uint32_t len, uint32_t m, uint32_t l, uint32_t f)
{
	struct audio_port_data *port = &ac->port[0];

	dsp.last = port->dsp_buf;
	port->dsp_buf = (port->dsp_buf + 1) % port->num_periods;
	if (dsp.open)
		dsp.held++;
	else
		answer(APR_BASIC_RSP_RESULT, ASM_DATA_CMD_WRITE_V2, 1);
	return 0;
}

static void deliver(void);
#define wait_event_timeout(wq, cond, t) (deliver(), (cond) ? 1 : 0)

static struct audio_client *q6asm_get_audio_client(struct q6asm *a, int session)
{
	client.refcount.n++;
	return &client;
}

static int q6asm_read(struct audio_client *ac, uint32_t id) { return 0; }
static void snd_pcm_period_elapsed(struct snd_pcm_substream *s) { elapsed++; }
static int snd_pcm_lib_period_bytes(struct snd_pcm_substream *s) { return 1920; }
#define snd_soc_substream_to_rtd(s) (&rtd_)
#define snd_soc_component_get_drvdata(c) ((c)->dev->drvdata)
static int q6asm_ac_send_cmd_sync(struct audio_client *ac, struct apr_pkt *pkt);

static int q6asm_cmd(struct audio_client *ac, uint32_t id, int cmd)
{
	struct apr_pkt pkt = { .hdr.opcode = ASM_STREAM_CMD_CLOSE };

	return q6asm_ac_send_cmd_sync(ac, &pkt);
}

static int q6asm_unmap_memory_regions(unsigned int dir, struct audio_client *ac)
{
	free(ac->port[dir].buf);
	ac->port[dir].buf = NULL;
	return 0;
}

#define GFP_ATOMIC 0
#define kcalloc(n, s, f) calloc(n, s)
#define EXPORT_SYMBOL_GPL(f)
static int __q6asm_memory_map_regions(struct audio_client *ac, int dir, size_t sz, unsigned int n, bool c) { return 0; }
static void q6asm_audio_client_free_buf(struct audio_client *ac, struct audio_port_data *port) { }
int q6asm_map_memory_regions(unsigned int dir, struct audio_client *ac, phys_addr_t phys, size_t sz, unsigned int n);

static int q6asm_open_write(struct audio_client *ac, uint32_t id, uint32_t f, u32 p, uint16_t bits, bool g)
{
	if (dsp.open) {
		printf("  opened while open\n");
		fails++;
	}
	dsp.open = true;
	dsp.opens++;
	return 0;
}

static int q6asm_open_read(struct audio_client *ac, uint32_t id, uint32_t f, uint16_t bits) { return 0; }
static int q6asm_get_session_id(struct audio_client *ac) { return ac->session; }
static int q6routing_stream_open(int fe, int perf, int id, int stream) { return 0; }
static void q6routing_stream_close(int fe, int stream) { }
static int q6asm_media_format_block_multi_ch_pcm(struct audio_client *ac, uint32_t id, uint32_t r, uint32_t c, void *m,
						 uint16_t b) { return 0; }
static int q6asm_enc_cfg_blk_pcm_format_support(struct audio_client *ac, uint32_t id, uint32_t r, uint32_t c, uint16_t b)
{ return 0; }

#include "code.h"

static void deliver(void)
{
	for (int i = 0; i < dsp.n; i++) {	/* an answer can lead to more of them */
		struct aprv2_ibasic_rsp_result_t r = { dsp.q[i].a, dsp.q[i].b };
		struct apr_resp_pkt p = { .hdr = { .opcode = dsp.q[i].opcode }, .payload = &r };

		q6asm_stream_callback(&adev, &p, client.session);
	}
	dsp.n = 0;
}

static struct q6asm_dai_rtd prtd;
static struct snd_pcm_runtime runtime = { .private_data = &prtd, .rate = 48000, .channels = 2, .periods = 4 };
static struct snd_pcm_substream sub = { SNDRV_PCM_STREAM_PLAYBACK, &runtime };
static struct q6asm_dai_data dai_data;
static struct device dev = { &dai_data };
static struct snd_soc_component comp = { &dev };

static void playing(void)
{
	event_handler(ASM_CLIENT_EVENT_CMD_RUN_DONE, 0, NULL, &prtd);
}

static void check(bool ok, const char *what)
{
	printf("%s %s\n", ok ? "ok    " : "not ok", what);
	fails += !ok;
}

int main(void)
{
	bool zero = true, first = true;
	int ret = 0, i;

	adev.dev.drvdata = &asm_;
	client = (struct audio_client){ .session = 1, .cb = event_handler, .priv = &prtd, .io_mode = ASM_SYNC_IO_MODE,
					.adev = &adev, .dev = &dev };
	prtd = (struct q6asm_dai_rtd){ .substream = &sub, .phys = 0x1000, .pcm_size = 7680, .periods = 4,
				       .bits_per_sample = 16, .audio_client = &client, .stream_id = 1 };

	check(!q6asm_dai_prepare(&comp, &sub) && dsp.open, "the first start");
	verbose_log = false;
	for (i = 0; i < 1000 && !ret; i++) {
		playing();
		first &= !dsp.last;
		ret = q6asm_dai_prepare(&comp, &sub);
		zero &= !prtd.pcm_irq_pos;
	}
	verbose_log = true;
	check(zero, "each restart's position is 0, as ALSA's is");
	check(first, "each restart plays the ring from its first period");
	check(!ret && dsp.open && elapsed == 1000, "1000 restarts, each with a buffer handed back during the close");

	playing();
	dsp.lose_close_answer = true;
	ret = q6asm_dai_prepare(&comp, &sub);
	check(ret == -ETIMEDOUT, "a close without an answer is an error");
	ret = q6asm_dai_prepare(&comp, &sub);
	check(!ret && dsp.open, "the next restart opens the stream again");
	playing();
	check(dsp.held == 1, "and it plays");
	check(!client.refcount.n && !client.cmd_lock.held, "no reference or lock left");
	free(client.port[0].buf);
	printf("%s\n", fails ? "FAILED" : "all passed");
	return !!fails;
}
