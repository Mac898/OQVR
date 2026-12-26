// SPDX-License-Identifier: GPL-3.0-or-later
// oqvr-frames SECONDS: a line per window of SECONDS about the running application's frames, whichever application it
// is: made, shown, made but never shown, shown again, and when they were submitted and picked. A second line has the
// angle between the head when a picture lit up and the pose it was drawn for (SteamVR's record of it), before any turn
// SteamVR or Monado gave it. A third: SteamVR's own prediction of the head against what the head then did. A
// background client of SteamVR: it draws nothing, starts nothing, only reads the compositor's frame records, and ends with SteamVR.
// And a line per hand: what a client such as Steam Link's gets of the controller, and how far it moved. The PC's
// SteamVR answers the same questions about the controllers a stream brought it.
#include "frame_count.hpp"
#include "picture_turn.hpp"

#include <openvr.h>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <ctime>

static volatile sig_atomic_t g_stop;

static double
now_s()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void
sleep_ms(long ms)
{
	timespec t = {ms / 1000, ms % 1000 * 1000000};
	nanosleep(&t, nullptr);
}

static std::string
text(vr::IVRSystem *sys, vr::TrackedDeviceIndex_t dev, vr::ETrackedDeviceProperty prop)
{
	char b[vr::k_unMaxPropertyStringSize] = "";
	vr::ETrackedPropertyError err = vr::TrackedProp_Success;
	sys->GetStringTrackedDeviceProperty(dev, prop, b, sizeof(b), &err);
	return err != vr::TrackedProp_Success ? sys->GetPropErrorNameFromEnum(err) : b[0] ? b : "(empty)";
}

// One hand's controller over a window: the box its position stayed in.
struct Hand
{
	const char *name;
	vr::ETrackedControllerRole role;
	float lo[3], hi[3];
	unsigned looks, valid;
	float stick_lo[2] = {}, stick_hi[2] = {}, trigger = 0.0f, grip = 0.0f;
	uint64_t buttons = 0;

	void
	look(vr::IVRSystem *sys, const vr::TrackedDevicePose_t *poses)
	{
		looks++;
		const vr::TrackedDeviceIndex_t dev = sys->GetTrackedDeviceIndexForControllerRole(role);
		vr::VRControllerState_t st = {};
		if (dev < vr::k_unMaxTrackedDeviceCount && sys->GetControllerState(dev, &st, sizeof(st))) {
			const float at[2] = {st.rAxis[0].x, st.rAxis[0].y};
			for (int i = 0; i < 2; i++) {
				stick_lo[i] = std::min(stick_lo[i], at[i]);
				stick_hi[i] = std::max(stick_hi[i], at[i]);
			}
			trigger = std::max(trigger, st.rAxis[1].x);
			grip = std::max(grip, st.rAxis[2].x);
			buttons |= st.ulButtonPressed;
		}
		if (dev >= vr::k_unMaxTrackedDeviceCount || !poses[dev].bPoseIsValid) {
			return;
		}
		for (int i = 0; i < 3; i++) {
			const float at = poses[dev].mDeviceToAbsoluteTracking.m[i][3];
			lo[i] = valid == 0 ? at : std::min(lo[i], at);
			hi[i] = valid == 0 ? at : std::max(hi[i], at);
		}
		valid++;
	}

	void
	say(vr::IVRSystem *sys)
	{
		const vr::TrackedDeviceIndex_t dev = sys->GetTrackedDeviceIndexForControllerRole(role);
		if (dev >= vr::k_unMaxTrackedDeviceCount) {
			printf("controllers: %s: none\n", name);
		} else {
			vr::VRControllerState_t st;
			const float d[3] = {hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]};
			const float moved = valid == 0 ? 0.0f : sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
			printf("controllers: %s: device %u, type %s, manufacturer %s, serial %s, state %s, pose valid %u of %u, "
			       "moved %.1f cm, input available %s\n",
			       name, dev, text(sys, dev, vr::Prop_ControllerType_String).c_str(),
			       text(sys, dev, vr::Prop_ManufacturerName_String).c_str(),
			       text(sys, dev, vr::Prop_SerialNumber_String).c_str(),
			       sys->GetControllerState(dev, &st, sizeof(st)) ? "yes" : "no", valid, looks, moved * 100.0f,
			       sys->IsInputAvailable() ? "yes" : "no");
			printf("inputs: %s: stick x %.2f to %.2f, y %.2f to %.2f, trigger to %.2f, grip to %.2f, "
			       "buttons 0x%llx\n",
			       name, stick_lo[0], stick_hi[0], stick_lo[1], stick_hi[1], trigger, grip,
			       (unsigned long long)buttons);
		}
		looks = valid = 0;
		stick_lo[0] = stick_lo[1] = stick_hi[0] = stick_hi[1] = trigger = grip = 0.0f;
		buttons = 0;
	}
};

int
main(int argc, char **argv)
{
	const double window = argc == 2 ? atof(argv[1]) : 0.0;
	if (!(window >= 1.0 && window <= 3600.0)) {
		fprintf(stderr, "usage: oqvr-frames SECONDS (1 to 3600, given %s)\n", argc > 1 ? argv[1] : "nothing");
		return 64;
	}
	struct sigaction sa = {};
	sa.sa_handler = [](int) { g_stop = 1; };
	sigaction(SIGTERM, &sa, nullptr);
	sigaction(SIGINT, &sa, nullptr);

	vr::EVRInitError err = vr::VRInitError_None;
	vr::IVRSystem *sys = vr::VR_Init(&err, vr::VRApplication_Background);
	if (err != vr::VRInitError_None || sys == nullptr || vr::VRCompositor() == nullptr) {
		printf("frames: no report: SteamVR refused (%s)\n", vr::VR_GetVRInitErrorAsSymbol(err));
		return 1;
	}

	// The compositor holds 128 records, a second's at 120 frames/s: read well before one is overwritten.
	static vr::Compositor_FrameTiming held[128];
	oqvr::FrameRecord rec[128];
	oqvr::FrameCounter counter;
	Hand hands[] = {{"left", vr::TrackedControllerRole_LeftHand, {}, {}, 0, 0},
	                {"right", vr::TrackedControllerRole_RightHand, {}, {}, 0, 0}};
	static oqvr::HeadTrack head;
	static oqvr::PictureRecord pic[128];
	oqvr::PictureTurn turn;
	oqvr::Forecast forecast;
	oqvr::FrameClock frames_clock;
	double since = now_s();
	while (g_stop == 0) {
		// The head about once a refresh, between two reads of the records.
		for (int i = 0; i < 40 && g_stop == 0; i++) {
			sleep_ms(7);
			vr::TrackedDevicePose_t p;
			const double t = now_s();
			sys->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseRawAndUncalibrated, 0.0f, &p, 1);
			if (p.bPoseIsValid) {
				const oqvr::Quat q = oqvr::quat_of(p.mDeviceToAbsoluteTracking.m);
				const oqvr::Vec at = oqvr::place_of(p.mDeviceToAbsoluteTracking.m);
				const bool placed = p.eTrackingResult == vr::TrackingResult_Running_OK;
				head.add(t, q, at);
				sys->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseRawAndUncalibrated,
				                                     (float)oqvr::Forecast::AHEAD_S, &p, 1);
				if (p.bPoseIsValid) {
					forecast.add(t, q, oqvr::quat_of(p.mDeviceToAbsoluteTracking.m), at,
					             oqvr::place_of(p.mDeviceToAbsoluteTracking.m), placed);
				}
			}
		}
		vr::VREvent_t e;
		while (sys->PollNextEvent(&e, sizeof(e))) {
			if (e.eventType == vr::VREvent_Quit) {
				sys->AcknowledgeQuit_Exiting();
				g_stop = 1;
			}
		}
		const float hz = sys->GetFloatTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_DisplayFrequency_Float);
		held[0].m_nSize = sizeof(held[0]);
		const uint32_t n = std::min<uint32_t>(vr::VRCompositor()->GetFrameTimings(held, 128), 128);
		for (uint32_t i = 0; i < n; i++) {
			const vr::Compositor_FrameTiming &t = held[i];
			rec[i] = {t.m_nFrameIndex, t.m_nNumFramePresents, t.m_nNumMisPresented, t.m_flNewFrameReadyMs,
			          t.m_flCompositorUpdateStartMs};
		}
		counter.add(rec, n, hz > 1.0f ? 1000.0 / hz : 0.0);
		vr::TrackedDevicePose_t poses[vr::k_unMaxTrackedDeviceCount];
		sys->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, 0.0f, poses, vr::k_unMaxTrackedDeviceCount);
		for (Hand &h : hands) {
			h.look(sys, poses);
		}

		// The frames' times on our clock: the last vsync, by its age, is that of one of the newest.
		float age = 0.0f;
		uint64_t vsync = 0;
		const double asked = now_s();
		if (hz > 1.0f && sys->GetTimeSinceLastVsync(&age, &vsync)) {
			uint32_t newest = 0;
			double newest_s = 0;
			for (uint32_t i = 0; i < n; i++) {
				if (held[i].m_nFrameIndex > newest) {
					newest = held[i].m_nFrameIndex;
					newest_s = held[i].m_flSystemTimeInSeconds;
				}
			}
			const double to_light = sys->GetFloatTrackedDeviceProperty(
			    vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_SecondsFromVsyncToPhotons_Float);
			const double offset = n > 0 ? frames_clock.offset(asked - age, newest_s) : 0.0;
			turn.clock(frames_clock.same());
			uint32_t m = 0;
			for (uint32_t i = 0; i < n; i++) {
				const vr::Compositor_FrameTiming &t = held[i];
				if (t.m_HmdPose.bPoseIsValid) {
					pic[m++] = {t.m_nFrameIndex, t.m_nNumFramePresents,
					            t.m_flSystemTimeInSeconds + offset,
					            oqvr::quat_of(t.m_HmdPose.mDeviceToAbsoluteTracking.m),
					            oqvr::place_of(t.m_HmdPose.mDeviceToAbsoluteTracking.m)};
				}
			}
			// Late enough that the head's samples go past the light of the last one.
			const uint32_t behind = oqvr::FrameCounter::SETTLED + 2;
			if (m > 0 && newest > behind) {
				turn.add(pic, m, newest - behind, 1.0 / hz, to_light, head);
			}
		}
		const double now = now_s();
		if (now - since >= window || g_stop != 0) {
			forecast.settle(now, head);
			for (const std::string &l : {counter.line(now - since), turn.line(now - since), forecast.line()}) {
				if (!l.empty()) {
					puts(l.c_str());
				}
			}
			for (Hand &h : hands) {
				h.say(sys);
			}
			fflush(stdout);
			since = now;
		}
	}
	vr::VR_Shutdown();
	return 0;
}
