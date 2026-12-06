// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-wv-decbench: software decode throughput the way the WiVRn client's ffmpeg fallback decodes.
 *
 *   oqvr-wv-decbench FILE [--streams N] [--threads T] [--sws] [--loops L]
 *
 * FILE is an Annex-B H.264 (.h264) or HEVC (.hevc) elementary stream. Each of N streams (WiVRn sends one per eye:
 * N = 2) gets its own decoder (slice threads only, low delay, as the client) on its own thread and decodes the
 * whole file L times; with --sws every picture is also converted to RGB0 into a linear buffer as the client does
 * before its upload. Prints per-stream decode fps and the per-frame time distribution. Reads only FILE; writes
 * only stdout.
 */
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct job {
	const uint8_t *data;
	size_t size;
	enum AVCodecID id;
	int threads, sws, loops, index;
	int frames, errors, width, height;
	double seconds, ms_max, ms_sorted_p99;
	double *ms;
	int ms_cap;
};

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static int cmp_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}

static void *run(void *arg)
{
	struct job *j = arg;
	const AVCodec *codec = avcodec_find_decoder(j->id);
	AVCodecParserContext *parser = av_parser_init(j->id);
	AVCodecContext *ctx = avcodec_alloc_context3(codec);
	AVPacket *pkt = av_packet_alloc();
	AVFrame *frame = av_frame_alloc();
	struct SwsContext *sws = NULL;
	uint8_t *rgb = NULL;
	if (!codec || !parser || !ctx || !pkt || !frame) {
		fprintf(stderr, "stream %d: decoder setup failed\n", j->index);
		j->errors++;
		return NULL;
	}
	ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
	ctx->thread_type = FF_THREAD_SLICE;
	ctx->thread_count = j->threads;
	if (avcodec_open2(ctx, codec, NULL) < 0) {
		fprintf(stderr, "stream %d: avcodec_open2 failed\n", j->index);
		j->errors++;
		return NULL;
	}
	double t0 = now();
	for (int loop = 0; loop < j->loops; loop++) {
		const uint8_t *p = j->data;
		size_t left = j->size;
		while (left > 0 || p) {
			uint8_t *out = NULL;
			int out_size = 0;
			int used = av_parser_parse2(parser, ctx, &out, &out_size, left ? p : NULL, (int)left,
						    AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
			if (used < 0)
				break;
			if (left) {
				p += used;
				left -= used;
			} else {
				p = NULL;
			}
			if (!out_size)
				continue;
			double f0 = now();
			pkt->data = out;
			pkt->size = out_size;
			if (avcodec_send_packet(ctx, pkt) < 0) {
				j->errors++;
				continue;
			}
			while (avcodec_receive_frame(ctx, frame) == 0) {
				if (j->sws) {
					if (!sws) {
						/* as the client: plain YUV format with the range set, BT.709, RGBA */
						enum AVPixelFormat fmt = frame->format;
						int full = frame->color_range == AVCOL_RANGE_JPEG;
						if (fmt == AV_PIX_FMT_YUVJ420P) {
							fmt = AV_PIX_FMT_YUV420P;
							full = 1;
						}
						sws = sws_getContext(frame->width, frame->height, fmt, frame->width,
								     frame->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, NULL, NULL,
								     NULL);
						const int *k = sws_getCoefficients(SWS_CS_ITU709);
						sws_setColorspaceDetails(sws, k, full, k, 1, 0, 1 << 16, 1 << 16);
						rgb = malloc((size_t)frame->width * frame->height * 4);
					}
					uint8_t *dst[1] = {rgb};
					int stride[1] = {frame->width * 4};
					sws_scale(sws, (const uint8_t *const *)frame->data, frame->linesize, 0, frame->height,
						  dst, stride);
				}
				j->width = frame->width;
				j->height = frame->height;
				double ms = (now() - f0) * 1e3;
				if (j->frames < j->ms_cap)
					j->ms[j->frames] = ms;
				if (ms > j->ms_max)
					j->ms_max = ms;
				j->frames++;
				av_frame_unref(frame);
			}
		}
		av_parser_close(parser);
		parser = av_parser_init(j->id);
	}
	j->seconds = now() - t0;
	int n = j->frames < j->ms_cap ? j->frames : j->ms_cap;
	qsort(j->ms, n, sizeof(double), cmp_double);
	j->ms_sorted_p99 = n ? j->ms[(int)(n * 0.99) < n ? (int)(n * 0.99) : n - 1] : 0;
	sws_freeContext(sws);
	free(rgb);
	av_frame_free(&frame);
	av_packet_free(&pkt);
	avcodec_free_context(&ctx);
	av_parser_close(parser);
	return NULL;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: %s FILE.h264|FILE.hevc [--streams N] [--threads T] [--sws] [--loops L]\n", argv[0]);
		return 1;
	}
	const char *path = argv[1];
	int streams = 2, threads = 4, sws = 0, loops = 3;
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "--streams") && i + 1 < argc)
			streams = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--threads") && i + 1 < argc)
			threads = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--loops") && i + 1 < argc)
			loops = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--sws"))
			sws = 1;
		else {
			fprintf(stderr, "unknown argument %s\n", argv[i]);
			return 1;
		}
	}
	if (streams < 1 || streams > 4 || threads < 1 || threads > 16 || loops < 1 || loops > 100) {
		fprintf(stderr, "out of range: streams 1..4, threads 1..16, loops 1..100\n");
		return 1;
	}
	size_t len = strlen(path);
	enum AVCodecID id = len > 5 && !strcmp(path + len - 5, ".hevc") ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
	FILE *f = fopen(path, "rb");
	if (!f) {
		perror(path);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *data = malloc(size + AV_INPUT_BUFFER_PADDING_SIZE);
	if (!data || fread(data, 1, size, f) != (size_t)size) {
		fprintf(stderr, "%s: read failed\n", path);
		return 1;
	}
	memset(data + size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
	fclose(f);

	struct job jobs[4];
	pthread_t tid[4];
	double t0 = now();
	for (int i = 0; i < streams; i++) {
		jobs[i] = (struct job){.data = data, .size = size, .id = id, .threads = threads, .sws = sws, .loops = loops,
				       .index = i, .ms_cap = 100000};
		jobs[i].ms = calloc(jobs[i].ms_cap, sizeof(double));
		pthread_create(&tid[i], NULL, run, &jobs[i]);
	}
	int errors = 0;
	for (int i = 0; i < streams; i++) {
		pthread_join(tid[i], NULL);
		errors += jobs[i].errors;
	}
	double wall = now() - t0;
	double worst = 1e9;
	for (int i = 0; i < streams; i++) {
		struct job *j = &jobs[i];
		double fps = j->seconds > 0 ? j->frames / j->seconds : 0;
		if (fps < worst)
			worst = fps;
		printf("stream %d: %s %dx%d, %d frames in %.2f s = %.1f fps; per frame p99 %.2f ms, max %.2f ms\n", i,
		       id == AV_CODEC_ID_HEVC ? "hevc" : "h264", j->width, j->height, j->frames, j->seconds, fps,
		       j->ms_sorted_p99, j->ms_max);
	}
	printf("decbench: %s bytes=%ld streams=%d threads=%d sws=%d loops=%d wall=%.2f s min_stream_fps=%.1f errors=%d\n",
	       path, size, streams, threads, sws, loops, wall, worst, errors);
	return errors ? 2 : 0;
}
