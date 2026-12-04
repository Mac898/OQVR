// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Load check of a VIT library (libbasalt.so) the way Monado uses it (dlopen by path), built for the target and run
 * under qemu-user: version, create (no config file: calibration through the API), two KB4 cameras and the IMU,
 * start, a second of IMU samples and textured image pairs, stop, destroy.
 *
 *   vitcheck <path to libbasalt.so>
 */
#include "vit_interface.h"

#include <dlfcn.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define W 640
#define H 480

static double
now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

#define VIT_FNS                                                                                                        \
	X(vit_api_get_version)                                                                                         \
	X(vit_tracker_create)                                                                                          \
	X(vit_tracker_destroy)                                                                                         \
	X(vit_tracker_start)                                                                                           \
	X(vit_tracker_stop)                                                                                            \
	X(vit_tracker_push_imu_sample)                                                                                 \
	X(vit_tracker_push_img_sample)                                                                                 \
	X(vit_tracker_add_imu_calibration)                                                                             \
	X(vit_tracker_add_camera_calibration)                                                                          \
	X(vit_tracker_pop_pose)                                                                                        \
	X(vit_pose_destroy)

#define X(n) static PFN_##n n;
VIT_FNS
#undef X

int
main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: %s <libbasalt.so>\n", argv[0]);
		return 2;
	}
	void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
	if (lib == NULL) {
		printf("vitcheck: FAIL dlopen: %s\n", dlerror());
		return 1;
	}
#define X(n)                                                                                                           \
	n = (PFN_##n)dlsym(lib, #n);                                                                                   \
	if (n == NULL) {                                                                                               \
		printf("vitcheck: FAIL missing %s\n", #n);                                                            \
		return 1;                                                                                              \
	}
	VIT_FNS
#undef X
	uint32_t ma = 0, mi = 0, pa = 0;
	if (vit_api_get_version(&ma, &mi, &pa) != VIT_SUCCESS) {
		printf("vitcheck: FAIL version\n");
		return 1;
	}
	printf("vitcheck: VIT %u.%u.%u\n", ma, mi, pa);
	vit_config_t cfg = {.file = NULL, .cam_count = 2, .imu_count = 1, .show_ui = false};
	vit_tracker_t *t = NULL;
	if (vit_tracker_create(&cfg, &t) != VIT_SUCCESS || t == NULL) {
		printf("vitcheck: FAIL create\n");
		return 1;
	}
	for (uint32_t i = 0; i < 2; i++) {
		vit_camera_calibration_t c;
		memset(&c, 0, sizeof(c));
		c.camera_index = i;
		c.width = W;
		c.height = H;
		c.frequency = 30;
		c.fx = c.fy = 240;
		c.cx = 320;
		c.cy = 240;
		c.model = VIT_CAMERA_DISTORTION_KB4;
		c.distortion_count = 4;
		c.distortion[0] = -0.03;
		c.distortion[1] = 0.11;
		c.distortion[2] = -0.073;
		c.distortion[3] = 0.012;
		double tr[16] = {1, 0, 0, i ? 0.05 : -0.05, 0, -1, 0, -0.07, 0, 0, -1, 0, 0, 0, 0, 1};
		memcpy(c.transform, tr, sizeof(tr));
		if (vit_tracker_add_camera_calibration(t, &c) != VIT_SUCCESS) {
			printf("vitcheck: FAIL camera calibration\n");
			return 1;
		}
	}
	vit_imu_calibration_t ic;
	memset(&ic, 0, sizeof(ic));
	ic.imu_index = 0;
	ic.frequency = 1000;
	for (int k = 0; k < 3; k++) {
		ic.accel.transform[k * 3 + k] = 1;
		ic.gyro.transform[k * 3 + k] = 1;
		ic.accel.noise_std[k] = 0.016;
		ic.accel.bias_std[k] = 0.001;
		ic.gyro.noise_std[k] = 0.000282;
		ic.gyro.bias_std[k] = 0.0001;
	}
	if (vit_tracker_add_imu_calibration(t, &ic) != VIT_SUCCESS || vit_tracker_start(t) != VIT_SUCCESS) {
		printf("vitcheck: FAIL imu calibration / start\n");
		return 1;
	}
	uint8_t *img = malloc(W * H);
	srand(1);
	for (int i = 0; i < W * H; i++) {
		img[i] = (uint8_t)(((i / 7) % 3) * 60 + rand() % 40 + ((i / W / 16 + i % W / 16) % 2) * 100);
	}
	double t0 = now_s();
	int64_t ts0 = 1000000000;
	int frames = 0;
	for (int ms = 0; ms <= 1000; ms++) {
		vit_imu_sample_t s = {.timestamp = ts0 + ms * 1000000LL, .ax = 0, .ay = 0, .az = 9.81};
		vit_tracker_push_imu_sample(t, &s);
		if (ms > 0 && ms % 33 == 0) {
			for (uint32_t c = 0; c < 2; c++) {
				vit_img_sample_t is = {.cam_index = c, .timestamp = ts0 + ms * 1000000LL, .data = img,
				                       .width = W, .height = H, .stride = W, .size = W * H,
				                       .format = VIT_IMAGE_FORMAT_L8};
				vit_tracker_push_img_sample(t, &is);
			}
			frames++;
		}
	}
	vit_pose_t *p = NULL;
	int poses = 0;
	for (int tries = 0; tries < 200; tries++) {
		while (vit_tracker_pop_pose(t, &p) == VIT_SUCCESS && p != NULL) {
			poses++;
			vit_pose_destroy(p);
			p = NULL;
		}
		struct timespec ts = {0, 20000000};
		nanosleep(&ts, NULL);
	}
	vit_tracker_stop(t);
	vit_tracker_destroy(t);
	free(img);
	printf("vitcheck: %d frame pairs pushed, %d poses back, %.1f s (emulated)\n", frames, poses, now_s() - t0);
	printf("vitcheck: PASS\n");
	return 0;
}
