// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-gpu: a bounded first-open test for the Adreno GPU on the Quest 2 (hollywood).
 *
 * Opens the msm render node (/dev/dri/renderD128..), which makes the kernel load
 * the GPU (firmware, GMU boot, hardware init, zap shader), reads the GPU's
 * parameters and, with --write, submits one command buffer of a single
 * CP_MEM_WRITE packet that stores a known pattern into a second buffer, waits
 * for its fence and checks the pattern from the CPU. No shaders, no draw state,
 * no display: only msm GEM/submit ioctls on the render node. Everything it
 * allocates is freed when it closes the node.
 *
 * Exit codes (see README.md):
 *   0 done (info printed; with --write the pattern read back as written)
 *   1 usage error (nothing opened)
 *   2 refused: no msm render node, or the GPU parameters could not be read
 *   3 setup error (buffer allocation, iova or mmap) before any submit
 *   4 the submit ioctl failed
 *   5 the fence did not signal within --timeout, or the CPU wait failed
 *   6 the pattern did not read back as written
 *   7 stopped by the SIGALRM backstop (a call hung)
 *   8 a GPU fault was counted during the run (MSM_PARAM_FAULTS grew)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#include <drm/drm.h>
#include <drm/msm_drm.h>

#define Q2_VERSION "1"

/* System calls go through these names so that a host build can replace them. */
#ifndef Q2_FAKE_SYS
#define q2_open open
#define q2_close close
#define q2_ioctl ioctl
#define q2_mmap mmap
#define q2_munmap munmap
#define q2_clock_gettime clock_gettime
#define q2_alarm alarm
#endif

#define CP_TYPE7_PKT	0x70000000u
#define CP_MEM_WRITE	0x3du		/* adreno_pm4.xml */
#define BO_SIZE		4096u
#define NWORDS		4u		/* pattern words in one CP_MEM_WRITE */
#define BACKSTOP_S	20u		/* SIGALRM: no call may hang the tool */
#define MAX_TIMEOUT_S	10u

static const uint32_t pattern[NWORDS] = { 0x51c0ffeeu, 0x0a650a65u, 0xa5a5a5a5u, 0x00000001u };

/* Odd parity over the nibbles, as the kernel's PM4_PARITY() (adreno_gpu.h). */
uint32_t q2_pm4_parity(uint32_t val)
{
	return (0x9669u >> (0xfu & (val ^ (val >> 4) ^ (val >> 8) ^ (val >> 12) ^ (val >> 16) ^
				   (val >> 20) ^ (val >> 24) ^ (val >> 28)))) & 1u;
}

uint32_t q2_pkt7(uint32_t opcode, uint32_t cnt)
{
	return CP_TYPE7_PKT | cnt | (q2_pm4_parity(cnt) << 15) | ((opcode & 0x7fu) << 16) |
	       (q2_pm4_parity(opcode) << 23);
}

/* The command stream: one CP_MEM_WRITE of the pattern to iova. Returns its length in words. */
unsigned q2_cmdstream(uint32_t *cs, uint64_t iova)
{
	unsigned n = 0, i;

	cs[n++] = q2_pkt7(CP_MEM_WRITE, 2 + NWORDS);
	cs[n++] = (uint32_t)iova;
	cs[n++] = (uint32_t)(iova >> 32);
	for (i = 0; i < NWORDS; i++)
		cs[n++] = pattern[i];
	return n;
}

static void on_alarm(int sig)
{
	static const char msg[] = "oqvr-gpu: SIGALRM backstop: a call hung\n";
	ssize_t w;

	(void)sig;
	w = write(2, msg, sizeof(msg) - 1);
	(void)w;
	_exit(7);
}

static int get_param(int fd, uint32_t param, uint64_t *out)
{
	struct drm_msm_param p = { .pipe = MSM_PIPE_3D0, .param = param };

	if (q2_ioctl(fd, DRM_IOCTL_MSM_GET_PARAM, &p))
		return -errno;
	*out = p.value;
	return 0;
}

static int deadline(struct drm_msm_timespec *ts, unsigned secs)
{
	struct timespec now;

	if (q2_clock_gettime(CLOCK_MONOTONIC, &now))
		return -errno;
	ts->tv_sec = now.tv_sec + secs;
	ts->tv_nsec = now.tv_nsec;
	return 0;
}

/* Open the first render node whose driver is msm. Returns the fd or -1. */
static int open_msm(char *path, size_t len)
{
	int minor;

	for (minor = 128; minor < 136; minor++) {
		char name[16] = { 0 };
		struct drm_version v = { .name = name, .name_len = sizeof(name) - 1 };
		int fd;

		snprintf(path, len, "/dev/dri/renderD%d", minor);
		fd = q2_open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			continue;
		if (!q2_ioctl(fd, DRM_IOCTL_VERSION, &v) && !strcmp(name, "msm"))
			return fd;
		q2_close(fd);
	}
	return -1;
}

struct bo {
	uint32_t handle;
	uint64_t iova;
	uint32_t *map;
};

static int bo_new(int fd, struct bo *b, const char *what)
{
	struct drm_msm_gem_new n = { .size = BO_SIZE, .flags = MSM_BO_WC };
	struct drm_msm_gem_info gi = { 0 };
	void *m;

	if (q2_ioctl(fd, DRM_IOCTL_MSM_GEM_NEW, &n)) {
		fprintf(stderr, "oqvr-gpu: %s: GEM_NEW: %s\n", what, strerror(errno));
		return -1;
	}
	b->handle = n.handle;
	gi.handle = b->handle;
	gi.info = MSM_INFO_GET_IOVA;
	if (q2_ioctl(fd, DRM_IOCTL_MSM_GEM_INFO, &gi)) {
		fprintf(stderr, "oqvr-gpu: %s: GET_IOVA: %s\n", what, strerror(errno));
		return -1;
	}
	b->iova = gi.value;
	memset(&gi, 0, sizeof(gi));
	gi.handle = b->handle;
	gi.info = MSM_INFO_GET_OFFSET;
	if (q2_ioctl(fd, DRM_IOCTL_MSM_GEM_INFO, &gi)) {
		fprintf(stderr, "oqvr-gpu: %s: GET_OFFSET: %s\n", what, strerror(errno));
		return -1;
	}
	m = q2_mmap(NULL, BO_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)gi.value);
	if (m == MAP_FAILED) {
		fprintf(stderr, "oqvr-gpu: %s: mmap: %s\n", what, strerror(errno));
		return -1;
	}
	b->map = m;
	printf("bo %s: handle=%u iova=0x%llx\n", what, b->handle, (unsigned long long)b->iova);
	return 0;
}

static int usage(void)
{
	fprintf(stderr, "usage: oqvr-gpu [--write] [--timeout SECONDS (1-%u, default 2)]\n"
			"       oqvr-gpu --version\n", MAX_TIMEOUT_S);
	return 1;
}

int q2_main(int argc, char **argv)
{
	static const struct { uint32_t id; const char *name; } params[] = {
		{ MSM_PARAM_GPU_ID, "gpu_id" }, { MSM_PARAM_CHIP_ID, "chip_id" },
		{ MSM_PARAM_GMEM_SIZE, "gmem_size" }, { MSM_PARAM_MAX_FREQ, "max_freq" },
		{ MSM_PARAM_VA_START, "va_start" }, { MSM_PARAM_VA_SIZE, "va_size" },
		{ MSM_PARAM_SUSPENDS, "suspends" },
	};
	struct bo cmd = { 0 }, dst = { 0 };
	char path[32];
	int write_test = 0, i, fd, rc = 0;
	unsigned timeout = 2;
	uint64_t v = 0, faults0 = 0, faults1 = 0;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--write")) {
			write_test = 1;
		} else if (!strcmp(argv[i], "--timeout") && i + 1 < argc) {
			char *end;
			unsigned long t = strtoul(argv[++i], &end, 10);

			if (*end || t < 1 || t > MAX_TIMEOUT_S)
				return usage();
			timeout = (unsigned)t;
		} else if (!strcmp(argv[i], "--version")) {
			printf("oqvr-gpu %s\n", Q2_VERSION);
			return 0;
		} else {
			return usage();
		}
	}

	signal(SIGALRM, on_alarm);
	q2_alarm(BACKSTOP_S);
	printf("oqvr-gpu %s write=%d timeout=%u\n", Q2_VERSION, write_test, timeout);

	fd = open_msm(path, sizeof(path));
	if (fd < 0) {
		fprintf(stderr, "oqvr-gpu: no msm render node (/dev/dri/renderD128..135)\n");
		printf("exit: 2 (no render node)\n");
		return 2;
	}
	printf("open %s ok\n", path);	/* the GPU is loaded by the first open */

	for (i = 0; i < (int)(sizeof(params) / sizeof(params[0])); i++) {
		int e = get_param(fd, params[i].id, &v);

		if (e) {
			printf("param %s: error %s\n", params[i].name, strerror(-e));
			if (params[i].id == MSM_PARAM_GPU_ID || params[i].id == MSM_PARAM_CHIP_ID)
				rc = 2;
		} else {
			printf("param %s: 0x%llx\n", params[i].name, (unsigned long long)v);
		}
	}
	if (get_param(fd, MSM_PARAM_FAULTS, &faults0))
		faults0 = 0;
	printf("param faults: %llu\n", (unsigned long long)faults0);
	if (rc || !write_test)
		goto out;

	{
		struct drm_msm_gem_submit_bo bos[2];
		struct drm_msm_gem_submit_cmd sc = { 0 };
		struct drm_msm_gem_submit s = { 0 };
		struct drm_msm_wait_fence wf = { 0 };
		struct drm_msm_gem_cpu_prep cp = { 0 };
		unsigned n, bad = 0;

		if (bo_new(fd, &cmd, "cmd") || bo_new(fd, &dst, "dst")) {
			rc = 3;
			goto out;
		}
		memset(dst.map, 0, BO_SIZE);
		n = q2_cmdstream(cmd.map, dst.iova);

		bos[0] = (struct drm_msm_gem_submit_bo){ .flags = MSM_SUBMIT_BO_READ, .handle = cmd.handle,
							  .presumed = cmd.iova };
		bos[1] = (struct drm_msm_gem_submit_bo){ .flags = MSM_SUBMIT_BO_WRITE, .handle = dst.handle,
							  .presumed = dst.iova };
		sc.type = MSM_SUBMIT_CMD_BUF;
		sc.submit_idx = 0;
		sc.submit_offset = 0;
		sc.size = n * 4;
		s.flags = MSM_PIPE_3D0;
		s.nr_bos = 2;
		s.nr_cmds = 1;
		s.bos = (uintptr_t)bos;
		s.cmds = (uintptr_t)&sc;
		s.queueid = 0;
		if (q2_ioctl(fd, DRM_IOCTL_MSM_GEM_SUBMIT, &s)) {
			fprintf(stderr, "oqvr-gpu: GEM_SUBMIT: %s\n", strerror(errno));
			rc = 4;
			goto out;
		}
		printf("submit ok: fence=%u words=%u\n", s.fence, n);

		wf.fence = s.fence;
		wf.queueid = 0;
		if (deadline(&wf.timeout, timeout) || q2_ioctl(fd, DRM_IOCTL_MSM_WAIT_FENCE, &wf)) {
			fprintf(stderr, "oqvr-gpu: WAIT_FENCE: %s\n", strerror(errno));
			rc = 5;
			goto out;
		}
		cp.handle = dst.handle;
		cp.op = MSM_PREP_READ;
		if (deadline(&cp.timeout, timeout) || q2_ioctl(fd, DRM_IOCTL_MSM_GEM_CPU_PREP, &cp)) {
			fprintf(stderr, "oqvr-gpu: CPU_PREP: %s\n", strerror(errno));
			rc = 5;
			goto out;
		}
		printf("fence %u signalled\n", s.fence);
		for (i = 0; i < (int)NWORDS; i++) {
			printf("dst[%d]=0x%08x want 0x%08x\n", i, dst.map[i], pattern[i]);
			bad += dst.map[i] != pattern[i];
		}
		if (bad)
			rc = 6;
	}
out:
	if (cmd.map)
		q2_munmap(cmd.map, BO_SIZE);
	if (dst.map)
		q2_munmap(dst.map, BO_SIZE);	/* the GEM objects go with the close below */
	if (get_param(fd, MSM_PARAM_FAULTS, &faults1))
		faults1 = faults0;
	if (faults1 > faults0) {
		printf("param faults: %llu (+%llu during the run)\n", (unsigned long long)faults1,
		       (unsigned long long)(faults1 - faults0));
		if (!rc)
			rc = 8;
	}
	q2_close(fd);
	q2_alarm(0);
	printf("exit: %d (%s)\n", rc, rc == 0 ? "ok" : rc == 2 ? "params" : rc == 3 ? "setup" :
	       rc == 4 ? "submit" : rc == 5 ? "fence" : rc == 6 ? "pattern" : "fault");
	return rc;
}

#ifndef Q2_FAKE_SYS
int main(int argc, char **argv)
{
	return q2_main(argc, argv);
}
#endif
