// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-xrtest: the smallest OpenXR test client for the Quest 2 panel.
 *
 * Loads Monado's OpenXR runtime (the service's IPC client runtime: oqvr-xrtest-run starts the service first)
 * directly through xrNegotiateLoaderRuntimeInterface, without an OpenXR loader, and draws a world-locked sky grid
 * with a yellow ring around world forward into one projection layer (XR_KHR_vulkan_enable2) for --seconds
 * or, with --seconds 0, until SIGTERM, SIGINT, SIGHUP or SIGQUIT. Then it ends the session and destroys
 * everything, which makes the runtime put the console back on the panel.
 *
 *   oqvr-xrtest --info          instance, system, views, Vulkan device; no session (no display change)
 *   oqvr-xrtest [--seconds N]   the run: N s (5..86400, default 30), or 0 = until a signal ends it (not with
 *                               --align or --depth, which count down)
 *   oqvr-xrtest --align ...     the same scene plus, per eye and locked to the view, an up arrow and the
 *                               eye's letter (L red / R green) near the centre: a wrong eye, rotation or
 *                               mirror shows as a wrong letter, a sideways or down arrow, or a mirrored letter;
 *                               and an orange cross in a ring 2 m straight ahead (world-locked, drawn from each
 *                               eye's own position): it fuses only if the two eyes' images converge on 2 m
 *   oqvr-xrtest --depth KIND ...  a depth test scene (a floor with a 1 m grid, an A4 sheet at 0.5 m, a checkerboard
 *                               at 1 m, the orange cross at 2 m, a door at 5 m, a post at 10 m, the sky) while one
 *                               parameter steps slowly up its range and back down over the run, its value drawn in
 *                               both eyes (and the seconds left): KIND ipd = the eye separation the scene is drawn
 *                               with, 54..72 mm; dx = each eye's view turned as if its lens centre were that many
 *                               mm further out (+) or in (-), -4..+1; dy = both eyes as if the lens centres were
 *                               higher (+) or lower (-), -3..+3; dv = the right eye's as if higher and the left
 *                               eye's lower by half of it each, -1.5..+1.5. The submitted views stay the runtime's,
 *                               so the compositor shows exactly the shifted picture.
 *   --align and --depth also draw the seconds left.
 *   oqvr-xrtest --timecode FILE ...  a latency timecode on top of the scene, for a camera at the lens
 *                               (tools/latency): a strip of cells on the optical axis of both eyes
 *                               (oqvr_timecode.h) showing the Gray code of a counter that advances once per
 *                               submitted frame; one line per submitted frame in FILE: frame, code, locate, the
 *                               CLOCK_MONOTONIC ns when xrWaitFrame returned and when xrEndFrame returned,
 *                               predictedDisplayTime (as CLOCK_MONOTONIC ns when the runtime has
 *                               XR_KHR_convert_timespec_time). --timecode-locate S (default 3): for the first S s
 *                               from the first drawn frame every cell is white and the eyes are otherwise black,
 *                               so the reader can find the strip. OQVR_XRTEST_TC_SCALE (0.2..1),
 *                               OQVR_XRTEST_TC_UP_DEG and OQVR_XRTEST_TC_RIGHT_DEG (-20..20) shrink and move the
 *                               strip for a camera that cannot sit at the eye point.
 *   oqvr-xrtest --overlay ...   an overlay session (XR_EXTX_overlay, placement 1) beside another application's
 *                               session, for a runtime that runs as a service (OQVR_XRTEST_RUNTIME = its IPC
 *                               client runtime): no projection layer, only one quad, 0.6 m wide, 1.5 m ahead of
 *                               the first frame's view (world-locked), showing the left eye's sky grid; the main
 *                               session's visibility changes are logged. Not with --align, --depth or --timecode.
 *                               An in-process runtime grants the session but never shows it (no main session)
 *   oqvr-xrtest --version
 *
 * Environment: OQVR_XRTEST_RUNTIME (the runtime library, default <exe>/../svc/lib/libopenxr_monado.so),
 * OQVR_XRTEST_VULKAN (the Vulkan loader, default libvulkan.so.1). The runtime reads its own (OQVR_HMD_ENABLE,
 * OQVR_KMS_ENABLE, OQVR_OPTICS_FILE, ...); bin/oqvr-xrtest-run sets them.
 *
 * Exit codes: 0 ok, 1 usage, 2 refused (runtime, instance, system or session could not be created: no
 * display change), 5 run error, 6 stopped by a signal (clean end), 7 SIGALRM backstop, 9 Vulkan error.
 * The runtime's display target may itself exit with 3/4/5/7/8/9 (comp_q2kms_drm.h).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <libgen.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/prctl.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#define XR_USE_GRAPHICS_API_VULKAN
#define XR_USE_TIMESPEC
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>

#include "shaders_xr.h"
#include "oqvr_timecode.h"

#define Q2XR_NAME "oqvr-xrtest"
#define Q2XR_VERSION "7"

#define SECONDS_DEFAULT 30
#define SECONDS_MIN 5
#define SECONDS_MAX 86400	/* no ceiling that protects anything: a day, so the alarm stays in range */
#define ALARM_GRACE_S 30	/* after --seconds: well after the display target's own watchdog */
#define INFO_ALARM_S 30
#define VISIBLE_TIMEOUT_S 15	/* session must be running and rendering by then */
#define WINDDOWN_S 5		/* request exit -> session stopped */
#define STOP_GRACE_S 15		/* a stop signal -> the process has ended (else the SIGALRM backstop) */
#define FENCE_TIMEOUT_NS 2000000000ull
#define MAX_IMAGES 8
/* Degrees per mm on the panel at the lens centre: the lens model's tangent scale there (oqvr-hmd logs the model's
 * own value as "lens: 1 mm on the panel at the lens centre = ... deg"); --depth dx/dy/dv turn each eye's view by
 * value x this. */
#define DEG_PER_MM 1.4726

enum {
	EXIT_OK = 0,
	EXIT_USAGE = 1,
	EXIT_REFUSED = 2,
	EXIT_RUN = 5,
	EXIT_SIGNAL = 6,
	EXIT_ALARM = 7,
	EXIT_VK = 9,
};

static const char *exit_name(int c)
{
	switch (c) {
	case EXIT_OK: return "ok";
	case EXIT_USAGE: return "usage";
	case EXIT_REFUSED: return "refused";
	case EXIT_RUN: return "run error";
	case EXIT_SIGNAL: return "signal";
	case EXIT_ALARM: return "alarm";
	case EXIT_VK: return "vulkan error";
	default: return "error";
	}
}

#define SAY(...) do { printf("oqvr-xrtest: " __VA_ARGS__); fflush(stdout); } while (0)

/* ---- depth sweeps --------------------------------------------------------------------------------- */

struct sweep {
	const char *name, *label, *fmt, *unit;
	double lo, hi, step;
};

static const struct sweep SWEEPS[] = {
	{ "ipd", "IPD", "%.0f", "mm eye separation", 54.0, 72.0, 2.0 },
	{ "dx", "DX", "%+.1f", "mm lens centres out (+) / in (-), both eyes", -4.0, 1.0, 0.5 },
	{ "dy", "DY", "%+.1f", "mm lens centres up (+) / down (-), both eyes", -3.0, 3.0, 0.5 },
	{ "dv", "DV", "%+.2f", "mm right eye's lens centre up (+), left eye's down, half each", -1.5, 1.5, 0.25 },
};
#define NSWEEPS ((int)(sizeof(SWEEPS) / sizeof(SWEEPS[0])))

static int sweep_up(const struct sweep *w)
{
	return (int)lround((w->hi - w->lo) / w->step) + 1;
}

/* Up the range and back down: 2n-1 values over the run, each held for seconds / (2n-1). */
static double sweep_value(const struct sweep *w, double t, double seconds, int *step)
{
	int n = sweep_up(w), total = 2 * n - 1;
	int i = (int)floor(t / (seconds / total));

	if (i < 0)
		i = 0;
	if (i >= total)
		i = total - 1;
	*step = i;
	return i < n ? w->lo + i * w->step : w->hi - (i - n + 1) * w->step;
}

/* Text for the shader: up to 8 glyphs, 5 bits each, four to a float (exact integers below 2^20). */
static int glyph_code(char c)
{
	static const char order[] = " 0123456789-+.IPDXYVS";
	const char *p = c ? strchr(order, c) : NULL;

	return p ? (int)(p - order) : 0;
}

static void pack_text(const char *str, float *a, float *b)
{
	int v[2] = { 0, 0 };

	for (int i = 0; i < 8 && str[i]; i++)
		v[i / 4] |= glyph_code(str[i]) << (5 * (i % 4));
	*a = (float)v[0];
	if (b)
		*b = (float)v[1];
}

static XrQuaternionf quat_mul(XrQuaternionf p, XrQuaternionf q)
{
	XrQuaternionf r = {
		p.w * q.x + p.x * q.w + p.y * q.z - p.z * q.y,
		p.w * q.y - p.x * q.z + p.y * q.w + p.z * q.x,
		p.w * q.z + p.x * q.y - p.y * q.x + p.z * q.w,
		p.w * q.w - p.x * q.x - p.y * q.y - p.z * q.z,
	};
	return r;
}

/* ---- signals --------------------------------------------------------------------------------- */

static volatile sig_atomic_t g_stop_sig;

static void on_signal(int sig)
{
	if (!g_stop_sig) {
		g_stop_sig = sig;
		/* The clean end (session stopped, everything destroyed) gets STOP_GRACE_S; then the SIGALRM backstop. */
		alarm(STOP_GRACE_S);
	}
}

static void on_alarm(int sig)
{
	static const char m[] = "oqvr-xrtest: stop: SIGALRM backstop\nexit: 7 (alarm)\n";
	(void)sig;
	if (write(1, m, sizeof(m) - 1) < 0) {
		/* nothing else to do */
	}
	_exit(EXIT_ALARM);
}

static void install_signals(void)
{
	struct sigaction sa;
	int sigs[] = { SIGINT, SIGTERM, SIGHUP, SIGQUIT };

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigemptyset(&sa.sa_mask);
	for (unsigned i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++)
		sigaction(sigs[i], &sa, NULL);
	sa.sa_handler = on_alarm;
	sigaction(SIGALRM, &sa, NULL);
}

static const char *sig_name(int s)
{
	switch (s) {
	case SIGINT: return "SIGINT";
	case SIGTERM: return "SIGTERM";
	case SIGHUP: return "SIGHUP";
	case SIGQUIT: return "SIGQUIT";
	default: return "signal";
	}
}

static double now_s(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int64_t now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* ---- state ------------------------------------------------------------------------------------ */

struct vkfn {
	PFN_vkGetInstanceProcAddr GetInstanceProcAddr;
	PFN_vkGetDeviceProcAddr GetDeviceProcAddr;
	PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties;
	PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties;
	PFN_vkDestroyInstance DestroyInstance;
	PFN_vkDestroyDevice DestroyDevice;
	PFN_vkGetDeviceQueue GetDeviceQueue;
	PFN_vkDeviceWaitIdle DeviceWaitIdle;
	PFN_vkCreateCommandPool CreateCommandPool;
	PFN_vkDestroyCommandPool DestroyCommandPool;
	PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
	PFN_vkResetCommandBuffer ResetCommandBuffer;
	PFN_vkBeginCommandBuffer BeginCommandBuffer;
	PFN_vkEndCommandBuffer EndCommandBuffer;
	PFN_vkCreateFence CreateFence;
	PFN_vkDestroyFence DestroyFence;
	PFN_vkResetFences ResetFences;
	PFN_vkWaitForFences WaitForFences;
	PFN_vkQueueSubmit QueueSubmit;
	PFN_vkCreateRenderPass CreateRenderPass;
	PFN_vkDestroyRenderPass DestroyRenderPass;
	PFN_vkCreateImageView CreateImageView;
	PFN_vkDestroyImageView DestroyImageView;
	PFN_vkCreateFramebuffer CreateFramebuffer;
	PFN_vkDestroyFramebuffer DestroyFramebuffer;
	PFN_vkCreateShaderModule CreateShaderModule;
	PFN_vkDestroyShaderModule DestroyShaderModule;
	PFN_vkCreatePipelineLayout CreatePipelineLayout;
	PFN_vkDestroyPipelineLayout DestroyPipelineLayout;
	PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines;
	PFN_vkDestroyPipeline DestroyPipeline;
	PFN_vkCmdBeginRenderPass CmdBeginRenderPass;
	PFN_vkCmdEndRenderPass CmdEndRenderPass;
	PFN_vkCmdBindPipeline CmdBindPipeline;
	PFN_vkCmdSetViewport CmdSetViewport;
	PFN_vkCmdSetScissor CmdSetScissor;
	PFN_vkCmdPushConstants CmdPushConstants;
	PFN_vkCmdDraw CmdDraw;
	PFN_vkCmdClearAttachments CmdClearAttachments;
	PFN_vkCreateQueryPool CreateQueryPool;
	PFN_vkDestroyQueryPool DestroyQueryPool;
	PFN_vkCmdResetQueryPool CmdResetQueryPool;
	PFN_vkCmdWriteTimestamp CmdWriteTimestamp;
	PFN_vkGetQueryPoolResults GetQueryPoolResults;
};

struct view {
	XrSwapchain sc;
	uint32_t w, h, nimg;
	VkImage img[MAX_IMAGES];
	VkImageView iv[MAX_IMAGES];
	VkFramebuffer fb[MAX_IMAGES];
	VkCommandBuffer cmd;
	VkFence fence;
	int fence_pending;
};

struct app {
	void *rt_lib, *vk_lib;
	PFN_xrGetInstanceProcAddr gipa;
	XrInstance inst;
	XrSystemId sys;
	XrSession sess;
	XrSpace space;
	XrSessionState state;
	int running;
	struct vkfn vk;
	VkInstance vki;
	VkPhysicalDevice pd;
	VkDevice dev;
	VkQueue queue;
	uint32_t qfam;
	VkCommandPool pool;
	VkRenderPass rp;
	VkPipelineLayout layout;
	VkPipeline pipe;
	VkFormat fmt;
	struct view v[2];
	XrViewConfigurationView vcv[2];
	uint64_t frames, rendered;
	int align;
	int depth; /* -1, or the SWEEPS index */
	int depth_pinned; /* --depth-value: one fixed value instead of the sweep, for a still picture */
	double depth_pin;
	int seconds;
	int depth_step, depth_steps_shown;
	double depth_first, depth_last;
	int have_obj, logged_views;
	float obj[3];
	/* GPU time of the two eyes per frame (timestamps), if the queue has them. */
	VkQueryPool qpool;
	double ts_period_ns;
	uint64_t ts_mask;
	double gpu_ms_sum, gpu_ms_max, sec_gpu_ms_sum, sec_gpu_ms_max;
	uint64_t gpu_n, sec_gpu_n;
	/* --timecode: the strip on top of the scene and one line per submitted frame in tc_f; the locate phase
	 * (every cell white, the eyes black) for tc_locate_s from the first drawn frame */
	FILE *tc_f;
	double tc_locate_s, tc_t0;
	int tc_have_t0, tc_locate_now;
	uint32_t tc_frame;
	PFN_xrConvertTimeToTimespecTimeKHR tc_conv;
	/* --overlay: an overlay session with one quad (the left eye's picture) at quad_pose */
	int overlay, have_quad;
	XrPosef quad_pose;
};

#define XRFN(a, name) PFN_##name name = NULL; xr_get(a, #name, (PFN_xrVoidFunction *)&name)

static int xr_get(struct app *a, const char *name, PFN_xrVoidFunction *fn)
{
	XrResult r = a->gipa(a->inst, name, fn);

	if (r != XR_SUCCESS || !*fn) {
		SAY("error: %s not available (%d)\n", name, r);
		*fn = NULL;
		return -1;
	}
	return 0;
}

static int xr_fail(const char *what, XrResult r)
{
	SAY("error: %s -> XrResult %d\n", what, r);
	return r == XR_ERROR_FORM_FACTOR_UNAVAILABLE || r == XR_ERROR_RUNTIME_FAILURE ||
	       r == XR_ERROR_INITIALIZATION_FAILED ? EXIT_REFUSED : EXIT_RUN;
}

static int vk_fail(const char *what, VkResult r)
{
	SAY("error: %s -> VkResult %d\n", what, r);
	return EXIT_VK;
}

/* ---- loading -------------------------------------------------------------------------------- */

static int load_runtime(struct app *a, const char *argv0)
{
	char path[PATH_MAX], exe[PATH_MAX];
	const char *rt = getenv("OQVR_XRTEST_RUNTIME");
	const char *vkl = getenv("OQVR_XRTEST_VULKAN");
	PFN_xrNegotiateLoaderRuntimeInterface neg;
	XrNegotiateLoaderInfo li;
	XrNegotiateRuntimeRequest rr;
	XrResult r;
	ssize_t n;

	(void)argv0;
	if (!rt) {
		n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
		if (n <= 0) {
			SAY("refused: cannot find the runtime (set OQVR_XRTEST_RUNTIME)\n");
			return EXIT_REFUSED;
		}
		exe[n] = 0;
		snprintf(path, sizeof(path), "%s/../svc/lib/libopenxr_monado.so", dirname(exe));
		rt = path;
	}
	a->vk_lib = dlopen(vkl ? vkl : "libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
	if (!a->vk_lib) {
		SAY("refused: Vulkan loader: %s\n", dlerror());
		return EXIT_REFUSED;
	}
	a->vk.GetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(a->vk_lib, "vkGetInstanceProcAddr");
	if (!a->vk.GetInstanceProcAddr) {
		SAY("refused: vkGetInstanceProcAddr missing\n");
		return EXIT_REFUSED;
	}
	a->rt_lib = dlopen(rt, RTLD_NOW | RTLD_LOCAL);
	if (!a->rt_lib) {
		SAY("refused: runtime %s: %s\n", rt, dlerror());
		return EXIT_REFUSED;
	}
	neg = (PFN_xrNegotiateLoaderRuntimeInterface)dlsym(a->rt_lib, "xrNegotiateLoaderRuntimeInterface");
	if (!neg) {
		SAY("refused: runtime has no xrNegotiateLoaderRuntimeInterface\n");
		return EXIT_REFUSED;
	}
	memset(&li, 0, sizeof(li));
	li.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
	li.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
	li.structSize = sizeof(li);
	li.minInterfaceVersion = 1;
	li.maxInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
	li.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
	li.maxApiVersion = XR_MAKE_VERSION(1, 0x3ff, 0xfff);
	memset(&rr, 0, sizeof(rr));
	rr.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;
	rr.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION;
	rr.structSize = sizeof(rr);
	r = neg(&li, &rr);
	if (r != XR_SUCCESS || !rr.getInstanceProcAddr) {
		SAY("refused: runtime negotiation -> %d\n", r);
		return EXIT_REFUSED;
	}
	a->gipa = rr.getInstanceProcAddr;
	SAY("runtime: %s (interface %u, api %u.%u.%u)\n", rt, rr.runtimeInterfaceVersion,
	    XR_VERSION_MAJOR(rr.runtimeApiVersion), XR_VERSION_MINOR(rr.runtimeApiVersion),
	    XR_VERSION_PATCH(rr.runtimeApiVersion));
	return 0;
}

#define VKI(name) a->vk.name = (PFN_vk##name)a->vk.GetInstanceProcAddr(a->vki, "vk" #name)
#define VKD(name) a->vk.name = (PFN_vk##name)a->vk.GetDeviceProcAddr(a->dev, "vk" #name)

static int load_vk_device(struct app *a)
{
	VKI(GetDeviceProcAddr);
	if (!a->vk.GetDeviceProcAddr)
		return -1;
	VKD(DestroyDevice); VKD(GetDeviceQueue); VKD(DeviceWaitIdle); VKD(CreateCommandPool);
	VKD(DestroyCommandPool); VKD(AllocateCommandBuffers); VKD(ResetCommandBuffer); VKD(BeginCommandBuffer);
	VKD(EndCommandBuffer); VKD(CreateFence); VKD(DestroyFence); VKD(ResetFences); VKD(WaitForFences);
	VKD(QueueSubmit); VKD(CreateRenderPass); VKD(DestroyRenderPass); VKD(CreateImageView);
	VKD(DestroyImageView); VKD(CreateFramebuffer); VKD(DestroyFramebuffer); VKD(CreateShaderModule);
	VKD(DestroyShaderModule); VKD(CreatePipelineLayout); VKD(DestroyPipelineLayout);
	VKD(CreateGraphicsPipelines); VKD(DestroyPipeline); VKD(CmdBeginRenderPass); VKD(CmdEndRenderPass);
	VKD(CmdBindPipeline); VKD(CmdSetViewport); VKD(CmdSetScissor); VKD(CmdPushConstants); VKD(CmdDraw);
	VKD(CmdClearAttachments);
	VKD(CreateQueryPool); VKD(DestroyQueryPool); VKD(CmdResetQueryPool); VKD(CmdWriteTimestamp);
	VKD(GetQueryPoolResults);
	return a->vk.CmdDraw && a->vk.QueueSubmit && a->vk.CreateGraphicsPipelines ? 0 : -1;
}

/* ---- instance, system, Vulkan ---------------------------------------------------------------- */

static int create_instance(struct app *a)
{
	const char *exts[3] = { XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME };
	XrInstanceCreateInfo ci = { .type = XR_TYPE_INSTANCE_CREATE_INFO };
	XrInstanceProperties ip = { .type = XR_TYPE_INSTANCE_PROPERTIES };
	XrSystemGetInfo sgi = { .type = XR_TYPE_SYSTEM_GET_INFO, .formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY };
	XrSystemProperties sp = { .type = XR_TYPE_SYSTEM_PROPERTIES };
	XrResult r;
	uint32_t n = 0;

	snprintf(ci.applicationInfo.applicationName, sizeof(ci.applicationInfo.applicationName), Q2XR_NAME);
	ci.applicationInfo.applicationVersion = 1;
	ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
	ci.enabledExtensionCount = 1;
	ci.enabledExtensionNames = exts;

	/* --timecode: predictedDisplayTime as CLOCK_MONOTONIC in the frame log, when the runtime can convert it */
	int timespec_ext = 0, overlay_ext = 0;
	PFN_xrEnumerateInstanceExtensionProperties xrEnumerateInstanceExtensionProperties = NULL;
	if ((a->tc_f || a->overlay) && a->gipa(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties",
			       (PFN_xrVoidFunction *)&xrEnumerateInstanceExtensionProperties) == XR_SUCCESS &&
	    xrEnumerateInstanceExtensionProperties) {
		XrExtensionProperties props[128];
		uint32_t cnt = 0;

		for (int i = 0; i < 128; i++)
			props[i] = (XrExtensionProperties){ .type = XR_TYPE_EXTENSION_PROPERTIES };
		if (xrEnumerateInstanceExtensionProperties(NULL, 128, &cnt, props) == XR_SUCCESS) {
			for (uint32_t i = 0; i < cnt && i < 128; i++) {
				if (!strcmp(props[i].extensionName, XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME))
					timespec_ext = a->tc_f != NULL;
				else if (!strcmp(props[i].extensionName, XR_EXTX_OVERLAY_EXTENSION_NAME))
					overlay_ext = 1;
			}
		}
	}
	if (timespec_ext)
		exts[ci.enabledExtensionCount++] = XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME;
	if (a->overlay) {
		if (!overlay_ext) {
			SAY("refused: the runtime has no %s (--overlay)\n", XR_EXTX_OVERLAY_EXTENSION_NAME);
			return EXIT_REFUSED;
		}
		exts[ci.enabledExtensionCount++] = XR_EXTX_OVERLAY_EXTENSION_NAME;
	}

	PFN_xrCreateInstance xrCreateInstance = NULL;
	if (a->gipa(XR_NULL_HANDLE, "xrCreateInstance", (PFN_xrVoidFunction *)&xrCreateInstance) != XR_SUCCESS)
		return EXIT_REFUSED;
	r = xrCreateInstance(&ci, &a->inst);
	if (r != XR_SUCCESS)
		return xr_fail("xrCreateInstance", r) == EXIT_RUN ? EXIT_REFUSED : EXIT_REFUSED;
	if (timespec_ext)
		xr_get(a, "xrConvertTimeToTimespecTimeKHR", (PFN_xrVoidFunction *)&a->tc_conv);
	if (a->tc_f)
		SAY("timecode: pdt column is %s\n", a->tc_conv ? "CLOCK_MONOTONIC ns (XR_KHR_convert_timespec_time)" :
		    "the runtime's XrTime (no XR_KHR_convert_timespec_time)");

	XRFN(a, xrGetInstanceProperties);
	XRFN(a, xrGetSystem);
	XRFN(a, xrGetSystemProperties);
	XRFN(a, xrEnumerateViewConfigurationViews);
	if (!xrGetInstanceProperties || !xrGetSystem || !xrGetSystemProperties || !xrEnumerateViewConfigurationViews)
		return EXIT_REFUSED;
	if (xrGetInstanceProperties(a->inst, &ip) == XR_SUCCESS)
		SAY("instance: %s %u.%u.%u\n", ip.runtimeName, XR_VERSION_MAJOR(ip.runtimeVersion),
		    XR_VERSION_MINOR(ip.runtimeVersion), XR_VERSION_PATCH(ip.runtimeVersion));
	r = xrGetSystem(a->inst, &sgi, &a->sys);
	if (r != XR_SUCCESS) {
		xr_fail("xrGetSystem", r);
		return EXIT_REFUSED;
	}
	r = xrGetSystemProperties(a->inst, a->sys, &sp);
	if (r == XR_SUCCESS)
		SAY("system: %s max_layers=%u orientation_tracking=%d position_tracking=%d\n", sp.systemName,
		    sp.graphicsProperties.maxLayerCount, sp.trackingProperties.orientationTracking,
		    sp.trackingProperties.positionTracking);
	for (int i = 0; i < 2; i++)
		a->vcv[i].type = XR_TYPE_VIEW_CONFIGURATION_VIEW;
	r = xrEnumerateViewConfigurationViews(a->inst, a->sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n,
					      a->vcv);
	if (r != XR_SUCCESS || n != 2) {
		xr_fail("xrEnumerateViewConfigurationViews", r);
		return EXIT_REFUSED;
	}
	for (int i = 0; i < 2; i++)
		SAY("view %d: recommended %ux%u max %ux%u\n", i, a->vcv[i].recommendedImageRectWidth,
		    a->vcv[i].recommendedImageRectHeight, a->vcv[i].maxImageRectWidth,
		    a->vcv[i].maxImageRectHeight);
	return 0;
}

static int create_vulkan(struct app *a)
{
	XRFN(a, xrGetVulkanGraphicsRequirements2KHR);
	XRFN(a, xrCreateVulkanInstanceKHR);
	XRFN(a, xrGetVulkanGraphicsDevice2KHR);
	XRFN(a, xrCreateVulkanDeviceKHR);
	XrGraphicsRequirementsVulkan2KHR req = { .type = XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR };
	VkApplicationInfo ai = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = Q2XR_NAME,
		.apiVersion = VK_API_VERSION_1_1,
	};
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
	XrVulkanInstanceCreateInfoKHR xici = {
		.type = XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR,
		.systemId = a->sys,
		.pfnGetInstanceProcAddr = a->vk.GetInstanceProcAddr,
		.vulkanCreateInfo = &ici,
	};
	XrVulkanGraphicsDeviceGetInfoKHR gdi = { .type = XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR };
	float prio = 1.0f;
	VkDeviceQueueCreateInfo qci = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueCount = 1,
		.pQueuePriorities = &prio,
	};
	VkDeviceCreateInfo dci = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.queueCreateInfoCount = 1,
		.pQueueCreateInfos = &qci,
	};
	XrVulkanDeviceCreateInfoKHR xdci = {
		.type = XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR,
		.systemId = a->sys,
		.pfnGetInstanceProcAddr = a->vk.GetInstanceProcAddr,
		.vulkanCreateInfo = &dci,
	};
	VkQueueFamilyProperties qf[16];
	VkPhysicalDeviceProperties props;
	uint32_t nq = 16;
	VkResult vr;
	XrResult r;

	if (!xrGetVulkanGraphicsRequirements2KHR || !xrCreateVulkanInstanceKHR || !xrGetVulkanGraphicsDevice2KHR ||
	    !xrCreateVulkanDeviceKHR)
		return EXIT_REFUSED;
	r = xrGetVulkanGraphicsRequirements2KHR(a->inst, a->sys, &req);
	if (r != XR_SUCCESS)
		return xr_fail("xrGetVulkanGraphicsRequirements2KHR", r);
	r = xrCreateVulkanInstanceKHR(a->inst, &xici, &a->vki, &vr);
	if (r != XR_SUCCESS || vr != VK_SUCCESS) {
		SAY("error: xrCreateVulkanInstanceKHR -> %d / VkResult %d\n", r, vr);
		return EXIT_VK;
	}
	VKI(GetPhysicalDeviceQueueFamilyProperties);
	VKI(GetPhysicalDeviceProperties);
	VKI(DestroyInstance);
	gdi.systemId = a->sys;
	gdi.vulkanInstance = a->vki;
	r = xrGetVulkanGraphicsDevice2KHR(a->inst, &gdi, &a->pd);
	if (r != XR_SUCCESS)
		return xr_fail("xrGetVulkanGraphicsDevice2KHR", r);
	a->vk.GetPhysicalDeviceProperties(a->pd, &props);
	a->ts_period_ns = props.limits.timestampComputeAndGraphics ? (double)props.limits.timestampPeriod : 0.0;
	SAY("vulkan: device %s api %u.%u.%u\n", props.deviceName, VK_API_VERSION_MAJOR(props.apiVersion),
	    VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion));
	a->vk.GetPhysicalDeviceQueueFamilyProperties(a->pd, &nq, qf);
	for (a->qfam = 0; a->qfam < nq; a->qfam++)
		if (qf[a->qfam].queueFlags & VK_QUEUE_GRAPHICS_BIT)
			break;
	if (a->qfam == nq) {
		SAY("error: no graphics queue\n");
		return EXIT_VK;
	}
	{
		uint32_t bits = qf[a->qfam].timestampValidBits;
		if (bits == 0)
			a->ts_period_ns = 0.0;
		a->ts_mask = bits >= 64 ? ~0ULL : (bits ? (1ULL << bits) - 1 : 0);
	}
	qci.queueFamilyIndex = a->qfam;
	xdci.vulkanPhysicalDevice = a->pd;
	r = xrCreateVulkanDeviceKHR(a->inst, &xdci, &a->dev, &vr);
	if (r != XR_SUCCESS || vr != VK_SUCCESS) {
		SAY("error: xrCreateVulkanDeviceKHR -> %d / VkResult %d\n", r, vr);
		return EXIT_VK;
	}
	if (load_vk_device(a))
		return vk_fail("device functions", VK_ERROR_INITIALIZATION_FAILED);
	a->vk.GetDeviceQueue(a->dev, a->qfam, 0, &a->queue);
	return 0;
}

/* ---- session, swapchains, pipeline ----------------------------------------------------------- */

static int pick_format(struct app *a)
{
	XRFN(a, xrEnumerateSwapchainFormats);
	int64_t f[64];
	uint32_t n = 0;
	const VkFormat want[] = { VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB };

	if (!xrEnumerateSwapchainFormats ||
	    xrEnumerateSwapchainFormats(a->sess, 64, &n, f) != XR_SUCCESS)
		return -1;
	for (unsigned w = 0; w < 2; w++)
		for (uint32_t i = 0; i < n; i++)
			if (f[i] == want[w]) {
				a->fmt = want[w];
				return 0;
			}
	SAY("error: no sRGB RGBA8/BGRA8 swapchain format among %u\n", n);
	return -1;
}

static int create_pipeline(struct app *a)
{
	VkAttachmentDescription att = {
		.format = a->fmt,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
		.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
		.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
		.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
	};
	VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
	VkSubpassDescription sub = {
		.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
		.colorAttachmentCount = 1,
		.pColorAttachments = &ref,
	};
	VkSubpassDependency dep = {
		.srcSubpass = VK_SUBPASS_EXTERNAL,
		.dstSubpass = 0,
		.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
		.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
		.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
	};
	VkRenderPassCreateInfo rpci = {
		.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
		.attachmentCount = 1, .pAttachments = &att,
		.subpassCount = 1, .pSubpasses = &sub,
		.dependencyCount = 1, .pDependencies = &dep,
	};
	VkShaderModuleCreateInfo vsci = {
		.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.codeSize = sizeof(sky_vert_spv), .pCode = sky_vert_spv,
	};
	VkShaderModuleCreateInfo fsci = {
		.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.codeSize = sizeof(sky_frag_spv), .pCode = sky_frag_spv,
	};
	VkPushConstantRange pcr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128 };
	VkPipelineLayoutCreateInfo plci = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.pushConstantRangeCount = 1, .pPushConstantRanges = &pcr,
	};
	VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
	VkResult r;

	r = a->vk.CreateRenderPass(a->dev, &rpci, NULL, &a->rp);
	if (r)
		return vk_fail("vkCreateRenderPass", r);
	r = a->vk.CreatePipelineLayout(a->dev, &plci, NULL, &a->layout);
	if (r)
		return vk_fail("vkCreatePipelineLayout", r);
	r = a->vk.CreateShaderModule(a->dev, &vsci, NULL, &vs);
	if (!r)
		r = a->vk.CreateShaderModule(a->dev, &fsci, NULL, &fs);
	if (r)
		return vk_fail("vkCreateShaderModule", r);

	VkPipelineShaderStageCreateInfo st[2] = {
		{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		  .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
		{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		  .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
	};
	VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	VkPipelineInputAssemblyStateCreateInfo ia = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	};
	VkPipelineViewportStateCreateInfo vp = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
		.viewportCount = 1, .scissorCount = 1,
	};
	VkPipelineRasterizationStateCreateInfo rs = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		.polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
		.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
	};
	VkPipelineMultisampleStateCreateInfo ms = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
		.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
	};
	VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
	VkPipelineColorBlendStateCreateInfo cb = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
		.attachmentCount = 1, .pAttachments = &cba,
	};
	VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo ds = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
		.dynamicStateCount = 2, .pDynamicStates = dyn,
	};
	VkGraphicsPipelineCreateInfo gpci = {
		.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		.stageCount = 2, .pStages = st,
		.pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp,
		.pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb,
		.pDynamicState = &ds, .layout = a->layout, .renderPass = a->rp,
	};
	r = a->vk.CreateGraphicsPipelines(a->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &a->pipe);
	a->vk.DestroyShaderModule(a->dev, vs, NULL);
	a->vk.DestroyShaderModule(a->dev, fs, NULL);
	if (r)
		return vk_fail("vkCreateGraphicsPipelines", r);
	return 0;
}

static int create_session(struct app *a)
{
	XRFN(a, xrCreateSession);
	XRFN(a, xrCreateReferenceSpace);
	XRFN(a, xrCreateSwapchain);
	XRFN(a, xrEnumerateSwapchainImages);
	XrGraphicsBindingVulkan2KHR gb = {
		.type = XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR,
		.instance = a->vki, .physicalDevice = a->pd, .device = a->dev,
		.queueFamilyIndex = a->qfam, .queueIndex = 0,
	};
	/* --overlay: above the main session's layers (placement 1) */
	XrSessionCreateInfoOverlayEXTX ov = {
		.type = XR_TYPE_SESSION_CREATE_INFO_OVERLAY_EXTX, .sessionLayersPlacement = 1,
	};
	XrSessionCreateInfo sci = { .type = XR_TYPE_SESSION_CREATE_INFO, .next = &gb, .systemId = a->sys };
	XrReferenceSpaceCreateInfo rsci = {
		.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO,
		.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL,
		.poseInReferenceSpace = { .orientation = { 0, 0, 0, 1 } },
	};
	VkCommandPoolCreateInfo pci = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		.queueFamilyIndex = a->qfam,
	};
	XrResult r;
	VkResult vr;
	int rc;

	if (!xrCreateSession || !xrCreateReferenceSpace || !xrCreateSwapchain || !xrEnumerateSwapchainImages)
		return EXIT_REFUSED;
	if (a->overlay)
		gb.next = &ov;
	r = xrCreateSession(a->inst, &sci, &a->sess);
	if (r != XR_SUCCESS) {
		xr_fail("xrCreateSession", r);
		return EXIT_REFUSED;
	}
	r = xrCreateReferenceSpace(a->sess, &rsci, &a->space);
	if (r != XR_SUCCESS)
		return xr_fail("xrCreateReferenceSpace", r);
	if (pick_format(a))
		return EXIT_RUN;
	rc = create_pipeline(a);
	if (rc)
		return rc;
	vr = a->vk.CreateCommandPool(a->dev, &pci, NULL, &a->pool);
	if (vr)
		return vk_fail("vkCreateCommandPool", vr);

	for (int e = 0; e < 2; e++) {
		struct view *v = &a->v[e];
		XrSwapchainCreateInfo sc = {
			.type = XR_TYPE_SWAPCHAIN_CREATE_INFO,
			.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT,
			.format = a->fmt,
			.sampleCount = 1,
			.width = a->vcv[e].recommendedImageRectWidth,
			.height = a->vcv[e].recommendedImageRectHeight,
			.faceCount = 1, .arraySize = 1, .mipCount = 1,
		};
		XrSwapchainImageVulkan2KHR imgs[MAX_IMAGES];
		VkCommandBufferAllocateInfo cai = {
			.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
			.commandPool = a->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
			.commandBufferCount = 1,
		};
		VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };

		v->w = sc.width;
		v->h = sc.height;
		r = xrCreateSwapchain(a->sess, &sc, &v->sc);
		if (r != XR_SUCCESS)
			return xr_fail("xrCreateSwapchain", r);
		for (int i = 0; i < MAX_IMAGES; i++)
			imgs[i] = (XrSwapchainImageVulkan2KHR){ .type = XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR };
		r = xrEnumerateSwapchainImages(v->sc, MAX_IMAGES, &v->nimg,
					       (XrSwapchainImageBaseHeader *)imgs);
		if (r != XR_SUCCESS || !v->nimg)
			return xr_fail("xrEnumerateSwapchainImages", r);
		for (uint32_t i = 0; i < v->nimg; i++) {
			VkImageViewCreateInfo ivci = {
				.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
				.image = imgs[i].image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = a->fmt,
				.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
			};
			VkFramebufferCreateInfo fbci = {
				.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
				.renderPass = a->rp, .attachmentCount = 1,
				.width = v->w, .height = v->h, .layers = 1,
			};
			v->img[i] = imgs[i].image;
			vr = a->vk.CreateImageView(a->dev, &ivci, NULL, &v->iv[i]);
			if (vr)
				return vk_fail("vkCreateImageView", vr);
			fbci.pAttachments = &v->iv[i];
			vr = a->vk.CreateFramebuffer(a->dev, &fbci, NULL, &v->fb[i]);
			if (vr)
				return vk_fail("vkCreateFramebuffer", vr);
		}
		vr = a->vk.AllocateCommandBuffers(a->dev, &cai, &v->cmd);
		if (!vr)
			vr = a->vk.CreateFence(a->dev, &fci, NULL, &v->fence);
		if (vr)
			return vk_fail("command buffer/fence", vr);
		SAY("swapchain %d: %ux%u format %d images %u\n", e, v->w, v->h, a->fmt, v->nimg);
	}
	if (a->ts_period_ns > 0 && a->vk.CreateQueryPool) {
		VkQueryPoolCreateInfo qci = {
			.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
			.queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 4,
		};
		if (a->vk.CreateQueryPool(a->dev, &qci, NULL, &a->qpool))
			a->qpool = VK_NULL_HANDLE;
	}
	return 0;
}

/* ---- rendering ------------------------------------------------------------------------------- */

struct pc {
	float r0[4], r1[4], r2[4];
	float tan_lrud[4];
	float misc[4];
	float mode[4];
	float eye_pos[4]; /* the view's position */
	float obj_pos[4]; /* the 2 m object's centre */
};

static void quat_to_rows(const XrQuaternionf *q, float r0[4], float r1[4], float r2[4])
{
	float x = q->x, y = q->y, z = q->z, w = q->w;

	r0[0] = 1 - 2 * (y * y + z * z); r0[1] = 2 * (x * y - z * w);     r0[2] = 2 * (x * z + y * w);     r0[3] = 0;
	r1[0] = 2 * (x * y + z * w);     r1[1] = 1 - 2 * (x * x + z * z); r1[2] = 2 * (y * z - x * w);     r1[3] = 0;
	r2[0] = 2 * (x * z - y * w);     r2[1] = 2 * (y * z + x * w);     r2[2] = 1 - 2 * (x * x + y * y); r2[3] = 0;
}

/* The view the eye is drawn with: the runtime's, or in --depth the swept eye separation (positions about the
 * eyes' midpoint) and per-eye turn (yaw for dx, pitch for dy/dv; + = as if the lens centre were further out or
 * higher: the picture moves out or up). The layer still carries the runtime's view (frame()). */
static void depth_view(const struct app *a, int e, const XrView views[2], double value, XrView *out)
{
	const struct sweep *w = &SWEEPS[a->depth];
	double rad = value * DEG_PER_MM * M_PI / 180.0, yaw = 0, pitch = 0;

	*out = views[e];
	if (!strcmp(w->name, "ipd")) {
		XrVector3f p0 = views[0].pose.position, p1 = views[1].pose.position;
		float dx = p1.x - p0.x, dy = p1.y - p0.y, dz = p1.z - p0.z;
		float len = sqrtf(dx * dx + dy * dy + dz * dz), k = (float)(value / 1000.0 * 0.5) / fmaxf(len, 1e-6f);
		float sgn = e ? 1.0f : -1.0f;
		out->pose.position.x = 0.5f * (p0.x + p1.x) + sgn * k * dx;
		out->pose.position.y = 0.5f * (p0.y + p1.y) + sgn * k * dy;
		out->pose.position.z = 0.5f * (p0.z + p1.z) + sgn * k * dz;
		return;
	}
	if (!strcmp(w->name, "dx"))
		yaw = e ? rad : -rad;	/* the left eye's view turns right (towards the nose), the right eye's left */
	else if (!strcmp(w->name, "dy"))
		pitch = -rad;		/* both views turn down */
	else
		pitch = e ? -0.5 * rad : 0.5 * rad;
	XrQuaternionf qy = { 0, (float)sin(0.5 * yaw), 0, (float)cos(0.5 * yaw) };
	XrQuaternionf qx = { (float)sin(0.5 * pitch), 0, 0, (float)cos(0.5 * pitch) };
	out->pose.orientation = quat_mul(quat_mul(views[e].pose.orientation, qy), qx);
}

/* --timecode: the strip as cleared rectangles inside the render pass (no pipeline change); in the locate phase
 * the whole eye black first. The frame counter advances once per submitted frame. */
static void timecode_draw(struct app *a, struct view *v, const XrView *xv)
{
	struct q2tc_rect r[TC_RECTS_MAX];
	VkClearAttachment ca[2] = {
		{ .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 0, .clearValue.color.float32 = { 0, 0, 0, 1 } },
		{ .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 0, .clearValue.color.float32 = { 1, 1, 1, 1 } },
	};
	/* OQVR_XRTEST_TC_SCALE (0.2..1, default 1) shrinks the strip about the optical axis; OQVR_XRTEST_TC_UP_DEG and
	 * OQVR_XRTEST_TC_RIGHT_DEG (-20..20, default 0) move it up and right, for a camera that cannot sit at the eye
	 * point and sees only part of the field. The strip's proportions stay, so the reader needs none of the
	 * values. */
	const char *es = getenv("OQVR_XRTEST_TC_SCALE"), *eu = getenv("OQVR_XRTEST_TC_UP_DEG");
	const char *er = getenv("OQVR_XRTEST_TC_RIGHT_DEG");
	float k = es ? strtof(es, NULL) : 1.0f, up = eu ? strtof(eu, NULL) : 0.0f;
	float right = er ? strtof(er, NULL) : 0.0f, dx, dy;
	int n;

	if (!a->vk.CmdClearAttachments)
		return;
	if (a->tc_locate_now) {
		VkClearRect all = { .rect = { { 0, 0 }, { v->w, v->h } }, .baseArrayLayer = 0, .layerCount = 1 };

		a->vk.CmdClearAttachments(v->cmd, 1, &ca[0], 1, &all);
	}
	if (!(k >= 0.2f && k <= 1.0f))
		k = 1.0f;
	if (!(up >= -20.0f && up <= 20.0f))
		up = 0.0f;
	if (!(right >= -20.0f && right <= 20.0f))
		right = 0.0f;
	dy = tanf(up * 3.14159265f / 180.0f);
	dx = tanf(right * 3.14159265f / 180.0f);
	n = q2tc_rects(v->w, v->h, (tanf(xv->fov.angleLeft) - dx) / k, (tanf(xv->fov.angleRight) - dx) / k,
		       (tanf(xv->fov.angleUp) - dy) / k, (tanf(xv->fov.angleDown) - dy) / k, a->tc_frame,
		       a->tc_locate_now, r);
	for (int i = 0; i < n; i++) {
		VkClearRect cr = {
			.rect = { { r[i].x, r[i].y }, { r[i].w, r[i].h } }, .baseArrayLayer = 0, .layerCount = 1,
		};

		a->vk.CmdClearAttachments(v->cmd, 1, &ca[r[i].white ? 1 : 0], 1, &cr);
	}
}

static int render_view(struct app *a, int e, const XrView *xv, double t)
{
	/* Records and submits; finish_view waits for it and releases the image. */
	struct view *v = &a->v[e];
	XRFN(a, xrAcquireSwapchainImage);
	XRFN(a, xrWaitSwapchainImage);
	XRFN(a, xrReleaseSwapchainImage);
	XrSwapchainImageAcquireInfo ai = { .type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
	XrSwapchainImageWaitInfo wi = { .type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, .timeout = 1000000000 };
	VkCommandBufferBeginInfo bi = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
	};
	VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &v->cmd };
	VkViewport vp = { 0, 0, (float)v->w, (float)v->h, 0, 1 };
	VkRect2D sc = { { 0, 0 }, { v->w, v->h } };
	struct pc pc;
	uint32_t idx = 0;
	XrResult r;
	VkResult vr;

	if (!xrAcquireSwapchainImage || !xrWaitSwapchainImage || !xrReleaseSwapchainImage)
		return EXIT_RUN;
	r = xrAcquireSwapchainImage(v->sc, &ai, &idx);
	if (r != XR_SUCCESS || idx >= v->nimg)
		return xr_fail("xrAcquireSwapchainImage", r);
	r = xrWaitSwapchainImage(v->sc, &wi);
	if (r != XR_SUCCESS)
		return xr_fail("xrWaitSwapchainImage", r);

	memset(&pc, 0, sizeof(pc));
	quat_to_rows(&xv->pose.orientation, pc.r0, pc.r1, pc.r2);
	pc.tan_lrud[0] = tanf(xv->fov.angleLeft);
	pc.tan_lrud[1] = tanf(xv->fov.angleRight);
	pc.tan_lrud[2] = tanf(xv->fov.angleUp);
	pc.tan_lrud[3] = tanf(xv->fov.angleDown);
	pc.misc[0] = (float)e;
	pc.misc[1] = (float)t;
	pc.misc[2] = (float)v->w;
	pc.misc[3] = (float)v->h;
	pc.mode[0] = a->depth >= 0 ? 2.0f : a->align ? 1.0f : 0.0f;
	if (a->depth >= 0 || a->align) {
		char txt[24];
		int left = (int)ceil(a->seconds - t);

		snprintf(txt, sizeof(txt), "%d", left < 0 ? 0 : left);
		pack_text(txt, &pc.r2[3], NULL);
		if (a->depth >= 0) {
			const struct sweep *w = &SWEEPS[a->depth];
			char v[12];

			snprintf(v, sizeof(v), w->fmt, a->depth_last);
			snprintf(txt, sizeof(txt), "%s %s", w->label, v);
			pack_text(txt, &pc.r0[3], &pc.r1[3]);
		}
	}
	pc.eye_pos[0] = xv->pose.position.x;
	pc.eye_pos[1] = xv->pose.position.y;
	pc.eye_pos[2] = xv->pose.position.z;
	memcpy(pc.obj_pos, a->obj, sizeof(a->obj));

	VkRenderPassBeginInfo rbi = {
		.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		.renderPass = a->rp, .framebuffer = v->fb[idx],
		.renderArea = { { 0, 0 }, { v->w, v->h } },
	};
	vr = a->vk.ResetCommandBuffer(v->cmd, 0);
	if (!vr)
		vr = a->vk.BeginCommandBuffer(v->cmd, &bi);
	if (vr)
		return vk_fail("command buffer begin", vr);
	if (a->qpool) {
		a->vk.CmdResetQueryPool(v->cmd, a->qpool, (uint32_t)e * 2, 2);
		a->vk.CmdWriteTimestamp(v->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, a->qpool, (uint32_t)e * 2);
	}
	a->vk.CmdBeginRenderPass(v->cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
	a->vk.CmdBindPipeline(v->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, a->pipe);
	a->vk.CmdSetViewport(v->cmd, 0, 1, &vp);
	a->vk.CmdSetScissor(v->cmd, 0, 1, &sc);
	a->vk.CmdPushConstants(v->cmd, a->layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
	a->vk.CmdDraw(v->cmd, 3, 1, 0, 0);
	if (a->tc_f)
		timecode_draw(a, v, xv);
	a->vk.CmdEndRenderPass(v->cmd);
	if (a->qpool)
		a->vk.CmdWriteTimestamp(v->cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, a->qpool, (uint32_t)e * 2 + 1);
	vr = a->vk.EndCommandBuffer(v->cmd);
	if (!vr)
		vr = a->vk.ResetFences(a->dev, 1, &v->fence);
	if (!vr)
		vr = a->vk.QueueSubmit(a->queue, 1, &si, v->fence);
	if (vr)
		return vk_fail("vkQueueSubmit", vr);
	return 0;
}

static int finish_view(struct app *a, int e)
{
	struct view *v = &a->v[e];
	XRFN(a, xrReleaseSwapchainImage);
	XrSwapchainImageReleaseInfo ri = { .type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
	XrResult r;
	VkResult vr;

	if (!xrReleaseSwapchainImage)
		return EXIT_RUN;
	vr = a->vk.WaitForFences(a->dev, 1, &v->fence, VK_TRUE, FENCE_TIMEOUT_NS);
	if (vr) {
		if (vr == VK_TIMEOUT)
			SAY("error: view %d fence not signalled after 2000 ms\n", e);
		return vk_fail("vkWaitForFences", vr);
	}
	r = xrReleaseSwapchainImage(v->sc, &ri);
	if (r != XR_SUCCESS)
		return xr_fail("xrReleaseSwapchainImage", r);
	return 0;
}

static void gpu_time(struct app *a)
{
	uint64_t ts[4];
	double ms;

	if (!a->qpool)
		return;
	if (a->vk.GetQueryPoolResults(a->dev, a->qpool, 0, 4, sizeof(ts), ts, sizeof(uint64_t),
				      VK_QUERY_RESULT_64_BIT))
		return;
	ms = ((double)((ts[1] - ts[0]) & a->ts_mask) + (double)((ts[3] - ts[2]) & a->ts_mask)) * a->ts_period_ns / 1e6;
	if (ms < 0 || ms > 1000)
		return;
	a->gpu_ms_sum += ms;
	a->sec_gpu_ms_sum += ms;
	a->gpu_n++;
	a->sec_gpu_n++;
	if (ms > a->gpu_ms_max)
		a->gpu_ms_max = ms;
	if (ms > a->sec_gpu_ms_max)
		a->sec_gpu_ms_max = ms;
}

static int frame(struct app *a, double t)
{
	XRFN(a, xrWaitFrame);
	XRFN(a, xrBeginFrame);
	XRFN(a, xrEndFrame);
	XRFN(a, xrLocateViews);
	XrFrameWaitInfo fwi = { .type = XR_TYPE_FRAME_WAIT_INFO };
	XrFrameState fs = { .type = XR_TYPE_FRAME_STATE };
	XrFrameBeginInfo fbi = { .type = XR_TYPE_FRAME_BEGIN_INFO };
	XrView views[2] = { { .type = XR_TYPE_VIEW }, { .type = XR_TYPE_VIEW } };
	XrViewState vs = { .type = XR_TYPE_VIEW_STATE };
	XrCompositionLayerProjectionView pv[2];
	XrCompositionLayerProjection layer = { .type = XR_TYPE_COMPOSITION_LAYER_PROJECTION };
	XrCompositionLayerQuad quad = { .type = XR_TYPE_COMPOSITION_LAYER_QUAD };
	const XrCompositionLayerBaseHeader *layers[1] = { (const XrCompositionLayerBaseHeader *)&layer };
	XrFrameEndInfo fei = { .type = XR_TYPE_FRAME_END_INFO, .environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE };
	XrResult r;
	uint32_t n = 0;
	int rc, drew = 0;

	if (!xrWaitFrame || !xrBeginFrame || !xrEndFrame || !xrLocateViews)
		return EXIT_RUN;
	r = xrWaitFrame(a->sess, &fwi, &fs);
	if (r != XR_SUCCESS)
		return xr_fail("xrWaitFrame", r);
	int64_t t_wait_ns = now_ns();
	r = xrBeginFrame(a->sess, &fbi);
	if (r != XR_SUCCESS && r != XR_FRAME_DISCARDED)
		return xr_fail("xrBeginFrame", r);
	fei.displayTime = fs.predictedDisplayTime;
	if (fs.shouldRender) {
		XrViewLocateInfo vli = {
			.type = XR_TYPE_VIEW_LOCATE_INFO,
			.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
			.displayTime = fs.predictedDisplayTime, .space = a->space,
		};
		r = xrLocateViews(a->sess, &vli, &vs, 2, &n, views);
		if (r != XR_SUCCESS || n != 2)
			return xr_fail("xrLocateViews", r);
		if (!a->have_obj && a->depth >= 0) {
			/* The depth scene's anchor: the first frame's eye midpoint. */
			a->obj[0] = 0.5f * (views[0].pose.position.x + views[1].pose.position.x);
			a->obj[1] = 0.5f * (views[0].pose.position.y + views[1].pose.position.y);
			a->obj[2] = 0.5f * (views[0].pose.position.z + views[1].pose.position.z);
			a->have_obj = 1;
		}
		if (!a->have_obj) {
			/* The 2 m object: straight ahead of the first frame's eye midpoint, along its view direction. */
			const XrQuaternionf *q = &views[0].pose.orientation;
			float fx = -2 * (q->x * q->z + q->y * q->w), fy = -2 * (q->y * q->z - q->x * q->w);
			float fz = -(1 - 2 * (q->x * q->x + q->y * q->y));
			a->obj[0] = 0.5f * (views[0].pose.position.x + views[1].pose.position.x) + 2.0f * fx;
			a->obj[1] = 0.5f * (views[0].pose.position.y + views[1].pose.position.y) + 2.0f * fy;
			a->obj[2] = 0.5f * (views[0].pose.position.z + views[1].pose.position.z) + 2.0f * fz;
			a->have_obj = 1;
		}
		if (!a->logged_views) {
			for (int e = 0; e < 2; e++) {
				const XrView *v = &views[e];
				SAY("view %d (%s eye): position x=%+.4f y=%+.4f z=%+.4f m, orientation %.3f %.3f %.3f %.3f, "
				    "fov deg left=%.1f right=%.1f up=%.1f down=%.1f\n", e, e ? "right" : "left",
				    v->pose.position.x, v->pose.position.y, v->pose.position.z, v->pose.orientation.x,
				    v->pose.orientation.y, v->pose.orientation.z, v->pose.orientation.w,
				    v->fov.angleLeft * 57.29578f, v->fov.angleRight * 57.29578f, v->fov.angleUp * 57.29578f,
				    v->fov.angleDown * 57.29578f);
			}
			SAY("views: eye separation %.2f mm\n",
			    1000.0f * sqrtf((views[1].pose.position.x - views[0].pose.position.x) *
					    (views[1].pose.position.x - views[0].pose.position.x) +
					    (views[1].pose.position.y - views[0].pose.position.y) *
					    (views[1].pose.position.y - views[0].pose.position.y) +
					    (views[1].pose.position.z - views[0].pose.position.z) *
					    (views[1].pose.position.z - views[0].pose.position.z)));
			if (a->align)
				SAY("align: 2 m object at x=%+.3f y=%+.3f z=%+.3f\n", a->obj[0], a->obj[1], a->obj[2]);
			if (a->depth >= 0)
				SAY("depth: scene around the eyes' midpoint x=%+.3f y=%+.3f z=%+.3f (floor 1.6 m below)\n",
				    a->obj[0], a->obj[1], a->obj[2]);
			a->logged_views = 1;
		}
		XrView drawn[2] = { views[0], views[1] };
		if (a->depth >= 0) {
			int step = 0;
			double v = sweep_value(&SWEEPS[a->depth], t, a->seconds, &step);

			if (a->depth_pinned)
				v = a->depth_pin;

			if (!a->depth_steps_shown || step != a->depth_step) {
				if (!a->depth_steps_shown)
					a->depth_first = v;
				a->depth_steps_shown++;
				a->depth_step = step;
			}
			a->depth_last = v;
			for (int e = 0; e < 2; e++)
				depth_view(a, e, views, v, &drawn[e]);
		}
		if (a->tc_f) {
			double tn = now_s();

			if (!a->tc_have_t0) {
				a->tc_t0 = tn;
				a->tc_have_t0 = 1;
			}
			a->tc_locate_now = tn - a->tc_t0 < a->tc_locate_s;
		}
		if (a->overlay) {
			/* One quad with the left eye's picture, world-locked 1.5 m ahead of the first frame's view. */
			if (!a->have_quad) {
				const XrQuaternionf *q = &views[0].pose.orientation;
				float fx = -2 * (q->x * q->z + q->y * q->w), fy = -2 * (q->y * q->z - q->x * q->w);
				float fz = -(1 - 2 * (q->x * q->x + q->y * q->y));

				a->quad_pose.orientation = *q;
				a->quad_pose.position.x = 0.5f * (views[0].pose.position.x + views[1].pose.position.x) + 1.5f * fx;
				a->quad_pose.position.y = 0.5f * (views[0].pose.position.y + views[1].pose.position.y) + 1.5f * fy;
				a->quad_pose.position.z = 0.5f * (views[0].pose.position.z + views[1].pose.position.z) + 1.5f * fz;
				a->have_quad = 1;
				SAY("overlay: quad 0.6 m wide at x=%+.3f y=%+.3f z=%+.3f\n", a->quad_pose.position.x,
				    a->quad_pose.position.y, a->quad_pose.position.z);
			}
			rc = render_view(a, 0, &drawn[0], t);
			if (!rc)
				rc = finish_view(a, 0);
			if (rc)
				return rc;
			quad = (XrCompositionLayerQuad){
				.type = XR_TYPE_COMPOSITION_LAYER_QUAD, .space = a->space,
				.eyeVisibility = XR_EYE_VISIBILITY_BOTH, .pose = a->quad_pose,
				.subImage = { .swapchain = a->v[0].sc,
					      .imageRect = { { 0, 0 }, { (int32_t)a->v[0].w, (int32_t)a->v[0].h } } },
				.size = { 0.6f, 0.6f * (float)a->v[0].h / (float)a->v[0].w },
			};
			layers[0] = (const XrCompositionLayerBaseHeader *)&quad;
			fei.layerCount = 1;
			fei.layers = layers;
			drew = 1;
			goto end;
		}
		for (int e = 0; e < 2; e++) {
			rc = render_view(a, e, &drawn[e], t);
			if (rc)
				return rc;
		}
		for (int e = 0; e < 2; e++) {
			rc = finish_view(a, e);
			if (rc)
				return rc;
		}
		gpu_time(a);
		for (int e = 0; e < 2; e++) {
			pv[e] = (XrCompositionLayerProjectionView){
				.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW,
				.pose = views[e].pose, .fov = views[e].fov,
				.subImage = { .swapchain = a->v[e].sc,
					      .imageRect = { { 0, 0 }, { (int32_t)a->v[e].w, (int32_t)a->v[e].h } } },
			};
		}
		layer.space = a->space;
		layer.viewCount = 2;
		layer.views = pv;
		fei.layerCount = 1;
		fei.layers = layers;
		drew = 1;
	}
end:
	r = xrEndFrame(a->sess, &fei);
	if (r != XR_SUCCESS)
		return xr_fail("xrEndFrame", r);
	if (a->tc_f && drew) {
		int64_t pdt = fs.predictedDisplayTime;
		struct timespec pts;

		if (a->tc_conv && a->tc_conv(a->inst, fs.predictedDisplayTime, &pts) == XR_SUCCESS)
			pdt = (int64_t)pts.tv_sec * 1000000000 + pts.tv_nsec;
		fprintf(a->tc_f, "%u,%u,%d,%lld,%lld,%lld\n", a->tc_frame, q2tc_gray(a->tc_frame), a->tc_locate_now,
			(long long)t_wait_ns, (long long)now_ns(), (long long)pdt);
		a->tc_frame++;
		if (!(a->tc_frame % 120))
			fflush(a->tc_f);
	}
	a->frames++;
	a->rendered += drew;
	return 0;
}

static const char *state_name(XrSessionState s)
{
	switch (s) {
	case XR_SESSION_STATE_IDLE: return "IDLE";
	case XR_SESSION_STATE_READY: return "READY";
	case XR_SESSION_STATE_SYNCHRONIZED: return "SYNCHRONIZED";
	case XR_SESSION_STATE_VISIBLE: return "VISIBLE";
	case XR_SESSION_STATE_FOCUSED: return "FOCUSED";
	case XR_SESSION_STATE_STOPPING: return "STOPPING";
	case XR_SESSION_STATE_LOSS_PENDING: return "LOSS_PENDING";
	case XR_SESSION_STATE_EXITING: return "EXITING";
	default: return "UNKNOWN";
	}
}

/* Returns 0, or an exit code. */
static int poll_events(struct app *a)
{
	XRFN(a, xrPollEvent);
	XRFN(a, xrBeginSession);
	XRFN(a, xrEndSession);
	XrEventDataBuffer ev;
	XrResult r;

	if (!xrPollEvent || !xrBeginSession || !xrEndSession)
		return EXIT_RUN;
	for (;;) {
		ev.type = XR_TYPE_EVENT_DATA_BUFFER;
		ev.next = NULL;
		r = xrPollEvent(a->inst, &ev);
		if (r == XR_EVENT_UNAVAILABLE)
			return 0;
		if (r != XR_SUCCESS)
			return xr_fail("xrPollEvent", r);
		if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
			SAY("error: instance loss pending\n");
			return EXIT_RUN;
		}
		if (ev.type == XR_TYPE_EVENT_DATA_MAIN_SESSION_VISIBILITY_CHANGED_EXTX) {
			SAY("overlay: main session %s\n",
			    ((XrEventDataMainSessionVisibilityChangedEXTX *)&ev)->visible ? "visible" : "not visible");
			continue;
		}
		if (ev.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
			continue;
		a->state = ((XrEventDataSessionStateChanged *)&ev)->state;
		SAY("session: %s\n", state_name(a->state));
		if (a->state == XR_SESSION_STATE_READY) {
			XrSessionBeginInfo bi = {
				.type = XR_TYPE_SESSION_BEGIN_INFO,
				.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
			};
			r = xrBeginSession(a->sess, &bi);
			if (r != XR_SUCCESS)
				return xr_fail("xrBeginSession", r);
			a->running = 1;
		} else if (a->state == XR_SESSION_STATE_STOPPING) {
			r = xrEndSession(a->sess);
			if (r != XR_SUCCESS)
				return xr_fail("xrEndSession", r);
			a->running = 0;
		}
	}
}

static int run(struct app *a, int seconds)
{
	XRFN(a, xrRequestExitSession);
	double t0 = now_s(), sec = t0, end = seconds > 0 ? t0 + seconds : INFINITY;
	uint64_t f_last = 0;
	int rc, requested = 0, sec_i = 0, rendered_once = 0;
	double req_t = 0;

	if (!xrRequestExitSession)
		return EXIT_RUN;
	for (;;) {
		double t = now_s();

		rc = poll_events(a);
		if (rc)
			return rc;
		if (a->state == XR_SESSION_STATE_EXITING || a->state == XR_SESSION_STATE_LOSS_PENDING ||
		    (requested && a->state == XR_SESSION_STATE_IDLE && !a->running))
			break;
		if (!requested && (g_stop_sig || t >= end)) {
			if (g_stop_sig)
				SAY("stop: %s\n", sig_name(g_stop_sig));
			else
				SAY("stop: time limit\n");
			requested = 1;
			req_t = t;
			if (a->running) {
				XrResult r = xrRequestExitSession(a->sess);
				if (r != XR_SUCCESS)
					return xr_fail("xrRequestExitSession", r);
			} else {
				break;
			}
		}
		if (requested && t - req_t > WINDDOWN_S) {
			SAY("error: the session did not stop within %d s\n", WINDDOWN_S);
			return EXIT_RUN;
		}
		if (!requested && !rendered_once && t - t0 > VISIBLE_TIMEOUT_S) {
			SAY("error: no frame rendered within %d s (state %s)\n", VISIBLE_TIMEOUT_S,
			    state_name(a->state));
			return EXIT_RUN;
		}
		if (a->running) {
			rc = frame(a, t - t0);
			if (rc)
				return rc;
			if (a->rendered)
				rendered_once = 1;
		} else {
			usleep(10000);
		}
		if (t - sec >= 1.0) {
			sec_i++;
			SAY("t=%d frames=%llu rendered=%llu state=%s gpu_ms_avg=%.1f max=%.1f\n", sec_i,
			    (unsigned long long)(a->frames - f_last), (unsigned long long)a->rendered,
			    state_name(a->state), a->sec_gpu_n ? a->sec_gpu_ms_sum / (double)a->sec_gpu_n : 0.0,
			    a->sec_gpu_ms_max);
			a->sec_gpu_ms_sum = a->sec_gpu_ms_max = 0;
			a->sec_gpu_n = 0;
			f_last = a->frames;
			sec = t;
		}
	}
	SAY("total: frames=%llu rendered=%llu seconds=%.1f fps=%.1f\n", (unsigned long long)a->frames,
	    (unsigned long long)a->rendered, now_s() - t0, (double)a->frames / fmax(now_s() - t0, 1e-3));
	SAY("gpu: two eyes per frame avg=%.2f max=%.2f ms over %llu frames (timestamps %s)\n",
	    a->gpu_n ? a->gpu_ms_sum / (double)a->gpu_n : 0.0, a->gpu_ms_max, (unsigned long long)a->gpu_n,
	    a->qpool ? "on" : "off");
	if (a->depth >= 0) {
		const struct sweep *w = &SWEEPS[a->depth];
		SAY("depth: %s: %d of %d values shown, first %g, last %g\n", w->name, a->depth_steps_shown,
		    2 * sweep_up(w) - 1, a->depth_first, a->depth_last);
	}
	return g_stop_sig ? EXIT_SIGNAL : 0;
}

/* ---- teardown -------------------------------------------------------------------------------- */

static void teardown(struct app *a)
{
	if (a->dev && a->vk.DeviceWaitIdle) {
		a->vk.DeviceWaitIdle(a->dev);
		for (int e = 0; e < 2; e++) {
			struct view *v = &a->v[e];
			for (uint32_t i = 0; i < v->nimg; i++) {
				if (v->fb[i])
					a->vk.DestroyFramebuffer(a->dev, v->fb[i], NULL);
				if (v->iv[i])
					a->vk.DestroyImageView(a->dev, v->iv[i], NULL);
			}
			if (v->fence)
				a->vk.DestroyFence(a->dev, v->fence, NULL);
		}
		if (a->pool)
			a->vk.DestroyCommandPool(a->dev, a->pool, NULL);
		if (a->qpool && a->vk.DestroyQueryPool)
			a->vk.DestroyQueryPool(a->dev, a->qpool, NULL);
		if (a->pipe)
			a->vk.DestroyPipeline(a->dev, a->pipe, NULL);
		if (a->layout)
			a->vk.DestroyPipelineLayout(a->dev, a->layout, NULL);
		if (a->rp)
			a->vk.DestroyRenderPass(a->dev, a->rp, NULL);
	}
	if (a->inst) {
		XRFN(a, xrDestroySwapchain);
		XRFN(a, xrDestroySpace);
		XRFN(a, xrDestroySession);
		XRFN(a, xrDestroyInstance);
		for (int e = 0; e < 2; e++)
			if (a->v[e].sc && xrDestroySwapchain)
				xrDestroySwapchain(a->v[e].sc);
		if (a->space && xrDestroySpace)
			xrDestroySpace(a->space);
		if (a->sess && xrDestroySession)
			xrDestroySession(a->sess);
		if (a->dev && a->vk.DestroyDevice)
			a->vk.DestroyDevice(a->dev, NULL);
		a->dev = VK_NULL_HANDLE;
		if (xrDestroyInstance)
			xrDestroyInstance(a->inst);
		a->inst = XR_NULL_HANDLE;
	}
	if (a->vki && a->vk.DestroyInstance)
		a->vk.DestroyInstance(a->vki, NULL);
	SAY("teardown: done\n");
}

/* ---- main ------------------------------------------------------------------------------------ */

static void usage(void)
{
	fprintf(stderr, "usage: %s [--align | --depth ipd|dx|dy|dv | --overlay] [--timecode FILE [--timecode-locate S]] "
		"[--seconds 0|%d..%d] | --info | --version\n",
		Q2XR_NAME, SECONDS_MIN, SECONDS_MAX);
}

int main(int argc, char **argv)
{
	struct app a;
	int seconds = SECONDS_DEFAULT, info = 0, align = 0, depth = -1, pinned = 0, overlay = 0, rc;
	double pin = 0, tc_locate = 3.0;
	const char *tc_path = NULL;

	setvbuf(stdout, NULL, _IOLBF, 0);
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--version")) {
			printf("%s %s\n", Q2XR_NAME, Q2XR_VERSION);
			return 0;
		} else if (!strcmp(argv[i], "--info")) {
			info = 1;
		} else if (!strcmp(argv[i], "--align")) {
			align = 1;
		} else if (!strcmp(argv[i], "--overlay")) {
			overlay = 1;
		} else if (!strcmp(argv[i], "--depth") && i + 1 < argc) {
			i++;
			for (int k = 0; k < NSWEEPS; k++)
				if (!strcmp(argv[i], SWEEPS[k].name))
					depth = k;
			if (depth < 0) {
				usage();
				printf("exit: 1 (usage)\n");
				return EXIT_USAGE;
			}
		} else if (!strcmp(argv[i], "--depth-value") && i + 1 < argc) {
			char *end = NULL;
			pin = strtod(argv[++i], &end);
			if (!end || *end || !(pin >= -80.0 && pin <= 80.0)) {
				usage();
				printf("exit: 1 (usage)\n");
				return EXIT_USAGE;
			}
			pinned = 1;
		} else if (!strcmp(argv[i], "--timecode") && i + 1 < argc) {
			tc_path = argv[++i];
		} else if (!strcmp(argv[i], "--timecode-locate") && i + 1 < argc) {
			char *end = NULL;
			tc_locate = strtod(argv[++i], &end);
			if (!end || *end || !(tc_locate >= 0 && tc_locate <= SECONDS_MAX)) {
				usage();
				printf("exit: 1 (usage)\n");
				return EXIT_USAGE;
			}
		} else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) {
			char *end = NULL;
			long v = strtol(argv[++i], &end, 10);
			if (!end || *end || (v != 0 && (v < SECONDS_MIN || v > SECONDS_MAX))) {
				usage();
				printf("exit: 1 (usage)\n");
				return EXIT_USAGE;
			}
			seconds = (int)v;
		} else {
			usage();
			printf("exit: 1 (usage)\n");
			return EXIT_USAGE;
		}
	}
	if ((align && depth >= 0) || (pinned && depth < 0) || (seconds == 0 && (align || depth >= 0)) ||
	    (overlay && (align || depth >= 0 || tc_path))) {
		usage();
		printf("exit: 1 (usage)\n");
		return EXIT_USAGE;
	}
	prctl(PR_SET_NAME, Q2XR_NAME, 0, 0, 0);
	install_signals();
	/* The backstop of a run with a length; a run until a signal has none (the display target's liveness
	 * watchdog and the signal end it). */
	if (info || seconds > 0)
		alarm(info ? INFO_ALARM_S : (unsigned)(seconds + ALARM_GRACE_S));
	printf("%s %s mode=%s seconds=%d align=%d depth=%s%s\n", Q2XR_NAME, Q2XR_VERSION, info ? "info" : "run",
	       info ? 0 : seconds, align, depth >= 0 ? SWEEPS[depth].name : "off", overlay ? " overlay=1" : "");

	memset(&a, 0, sizeof(a));
	a.align = align;
	a.overlay = overlay;
	a.depth = depth;
	a.seconds = seconds;
	a.depth_pinned = pinned;
	a.depth_pin = pin;
	a.tc_locate_s = tc_locate;
	if (tc_path && !info) {
		a.tc_f = fopen(tc_path, "w");
		if (!a.tc_f) {
			printf("oqvr-xrtest: timecode: cannot write %s: %s\n", tc_path, strerror(errno));
			printf("exit: 1 (usage)\n");
			return EXIT_USAGE;
		}
		fprintf(a.tc_f, "# oqvr-xrtest timecode 1 bits=%d slots=%d slot_tan=%.4f fill=%.2f half_h_tan=%.4f locate_s=%.3f\n"
			"frame,code,locate,t_wait_ns,t_end_ns,pdt\n", TC_BITS, TC_SLOTS, (double)TC_SLOT_TAN,
			(double)TC_FILL, (double)TC_HALF_H_TAN, tc_locate);
		printf("oqvr-xrtest: timecode: strip of %d bits on the optical axis of both eyes, locate phase %.1f s, "
		       "frame log %s (frame,code,locate,t_wait_ns,t_end_ns,pdt; CLOCK_MONOTONIC ns, pdt = "
		       "predictedDisplayTime)\n", TC_BITS, tc_locate, tc_path);
	}
	if (depth >= 0 && !info) {
		const struct sweep *w = &SWEEPS[depth];
		int n = sweep_up(w);
		printf("oqvr-xrtest: depth: sweep %s (%s): %g .. %g step %g, up and back down, %d values, %.2f s each; "
		       "%.4f deg per mm\n", w->name, w->unit, w->lo, w->hi, w->step, 2 * n - 1,
		       (double)seconds / (2 * n - 1), DEG_PER_MM);
		if (pinned)
			printf("oqvr-xrtest: depth: pinned at %g (--depth-value: no sweep)\n", pin);
	}
	rc = load_runtime(&a, argv[0]);
	if (!rc)
		rc = create_instance(&a);
	if (!rc)
		rc = create_vulkan(&a);
	if (!rc && !info)
		rc = create_session(&a);
	if (!rc && !info)
		rc = run(&a, seconds);
	if (!rc && g_stop_sig)
		rc = EXIT_SIGNAL;
	teardown(&a);
	if (a.tc_f)
		fclose(a.tc_f);
	alarm(0);
	printf("exit: %d (%s)\n", rc, exit_name(rc));
	fflush(stdout);
	return rc;
}
