// SPDX-License-Identifier: GPL-3.0-or-later
// oqvr-colours [SECONDS [aside|mark]]: known colours in the middle of the view, one after another, SECONDS each
// (default 4), until SteamVR ends or a signal. An overlay of the running SteamVR, on the headset or on a PC that streams to one: the same
// program tells the headset's own picture from the stream's. It starts no SteamVR and changes no setting.
// aside: one small grey below the middle, SECONDS hidden and SECONDS shown in turn, to measure the picture beside it.
// mark: a white upright bar on black that stays in the room, 2 m ahead of the origin of SteamVR's raw space: where it lies
// on the display tells how far the picture trails the head.
#include <openvr.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vector>

struct Colour
{
	const char *name;
	uint8_t r, g, b;
};

// Greys first: they stay grey unless the colour part of a picture is wrong, whatever its brightness.
static const Colour kColours[] = {
    {"dark-grey", 64, 64, 64},  {"grey", 128, 128, 128},  {"light-grey", 192, 192, 192},
    {"red", 192, 64, 64},       {"green", 64, 192, 64},   {"blue", 64, 64, 192},
};
static const Colour kAside = {"aside", 128, 128, 128};
static const uint32_t kSize = 64;
// The mark: 3.6 m wide and high, so that its black covers the view while the head turns; the bar 8.4 cm, 2.4 degrees.
static const uint32_t kMarkSize = 512, kMarkBar = 12;
static const float kMarkWidth = 3.6f, kMarkAhead = 2.0f, kMarkHeight = 1.6f;

static volatile sig_atomic_t g_stop;

static double
now_s()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

// False once SteamVR wants to end.
static bool
wait_s(vr::IVRSystem *sys, double s)
{
	const double end = now_s() + s;
	while (now_s() < end && g_stop == 0) {
		const timespec t = {0, 50 * 1000 * 1000};
		nanosleep(&t, nullptr);
		vr::VREvent_t e;
		while (sys->PollNextEvent(&e, sizeof(e))) {
			if (e.eventType == vr::VREvent_Quit) {
				sys->AcknowledgeQuit_Exiting();
				g_stop = 1;
			}
		}
	}
	return g_stop == 0;
}

static vr::EVROverlayError
show_mark(vr::IVROverlay *ov, vr::VROverlayHandle_t h)
{
	std::vector<uint8_t> px(kMarkSize * kMarkSize * 4);
	for (uint32_t i = 0; i < kMarkSize * kMarkSize; i++) {
		const uint32_t x = i % kMarkSize;
		const bool bar = x >= (kMarkSize - kMarkBar) / 2 && x < (kMarkSize + kMarkBar) / 2;
		memset(&px[i * 4], bar ? 255 : 0, 3);
		px[i * 4 + 3] = 255;
	}
	const vr::HmdMatrix34_t pose = {{{1, 0, 0, 0}, {0, 1, 0, kMarkHeight}, {0, 0, 1, -kMarkAhead}}};
	ov->SetOverlayWidthInMeters(h, kMarkWidth);
	ov->SetOverlayTextureColorSpace(h, vr::ColorSpace_Gamma);
	ov->SetOverlaySortOrder(h, 100);
	vr::EVROverlayError e = ov->SetOverlayTransformAbsolute(h, vr::TrackingUniverseRawAndUncalibrated, &pose);
	if (e == vr::VROverlayError_None) {
		e = ov->SetOverlayRaw(h, px.data(), kMarkSize, kMarkSize, 4);
	}
	return e == vr::VROverlayError_None ? ov->ShowOverlay(h) : e;
}

int
main(int argc, char **argv)
{
	const double hold = argc > 1 ? atof(argv[1]) : 4.0;
	const bool aside = argc > 2 && strcmp(argv[2], "aside") == 0;
	const bool mark = argc > 2 && strcmp(argv[2], "mark") == 0;
	if (argc > (aside || mark ? 3 : 2) || !(hold >= 1.0 && hold <= 60.0)) {
		fprintf(stderr, "usage: oqvr-colours [SECONDS [aside|mark]] (1 to 60, given %s)\n", argc > 1 ? argv[1] : "nothing");
		return 64;
	}
	struct sigaction sa = {};
	sa.sa_handler = [](int) { g_stop = 1; };
	sigaction(SIGTERM, &sa, nullptr);
	sigaction(SIGINT, &sa, nullptr);

	// An overlay would start SteamVR; a background client is refused when it does not run.
	vr::EVRInitError err = vr::VRInitError_None;
	if (vr::VR_Init(&err, vr::VRApplication_Background) != nullptr) {
		vr::VR_Shutdown();
	}
	vr::IVRSystem *sys = err == vr::VRInitError_None ? vr::VR_Init(&err, vr::VRApplication_Overlay) : nullptr;
	if (err != vr::VRInitError_None || sys == nullptr || vr::VROverlay() == nullptr) {
		printf("colours: none shown: SteamVR refused (%s)\n", vr::VR_GetVRInitErrorAsSymbol(err));
		return 1;
	}
	vr::IVROverlay *ov = vr::VROverlay();
	vr::VROverlayHandle_t h = vr::k_ulOverlayHandleInvalid;
	// 2 m wide, 1 m before the eyes, with the head: it covers the middle of both eyes wherever the headset points.
	// Aside: 0.4 m wide, 19 to 37 degrees below the middle.
	const vr::HmdMatrix34_t pose = {{{1, 0, 0, 0}, {0, 1, 0, aside ? -0.55f : 0}, {0, 0, 1, -1}}};
	vr::EVROverlayError oe = ov->CreateOverlay("oqvr.colours", "Known colours", &h);
	if (mark && oe == vr::VROverlayError_None) {
		oe = show_mark(ov, h);
		printf("colours: %.3f mark: %s\n", now_s(), oe == vr::VROverlayError_None ? "shown" : "not shown");
		fflush(stdout);
		while (oe == vr::VROverlayError_None && wait_s(sys, hold)) {
		}
		if (oe != vr::VROverlayError_None) {
			printf("colours: stopped: %s\n", ov->GetOverlayErrorNameFromEnum(oe));
		}
		vr::VR_Shutdown();
		return oe != vr::VROverlayError_None;
	}
	if (oe == vr::VROverlayError_None) {
		oe = ov->SetOverlayWidthInMeters(h, aside ? 0.4f : 2.0f);
	}
	if (oe == vr::VROverlayError_None) {
		oe = ov->SetOverlayTextureColorSpace(h, vr::ColorSpace_Gamma);
	}
	if (oe == vr::VROverlayError_None) {
		oe = ov->SetOverlayTransformTrackedDeviceRelative(h, vr::k_unTrackedDeviceIndex_Hmd, &pose);
	}
	std::vector<uint8_t> px(kSize * kSize * 4);
	for (size_t n = 0; oe == vr::VROverlayError_None; n = (n + 1) % (sizeof(kColours) / sizeof(kColours[0]))) {
		const Colour &c = aside ? kAside : kColours[n];
		for (size_t i = 0; i < px.size(); i += 4) {
			px[i] = c.r;
			px[i + 1] = c.g;
			px[i + 2] = c.b;
			px[i + 3] = 255;
		}
		if (aside) {
			ov->HideOverlay(h);
			printf("colours: %.3f %s: hidden\n", now_s(), c.name);
			fflush(stdout);
			if (!wait_s(sys, hold)) {
				break;
			}
		}
		oe = ov->SetOverlayRaw(h, px.data(), kSize, kSize, 4);
		if (oe == vr::VROverlayError_None) {
			oe = ov->ShowOverlay(h);
		}
		printf("colours: %.3f %s: R %d G %d B %d\n", now_s(), c.name, c.r, c.g, c.b);
		fflush(stdout);
		if (oe == vr::VROverlayError_None && !wait_s(sys, hold)) {
			break;
		}
	}
	if (oe != vr::VROverlayError_None) {
		printf("colours: stopped: %s\n", ov->GetOverlayErrorNameFromEnum(oe));
	}
	vr::VR_Shutdown();
	return oe != vr::VROverlayError_None;
}
