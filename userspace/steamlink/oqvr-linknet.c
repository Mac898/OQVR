// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * What Steam Link's client (vrlink) is told about the network and the video decoder; loaded into that program only,
 * with LD_PRELOAD, by `oqvr-steamvr vrlink`.
 *
 * The network: getifaddrs() here shows one interface, OQVR_LINK_DEV, with its IPv4 address: no stream
 * over the USB link. If the PC, OQVR_LINK_PC, is outside that interface's network (a PC behind a router), the netmask
 * shown is widened just enough to take the PC in. Only what this one program is told changes: the interface, its
 * routes and the packet filter do not, and packets go to the PC by the system's routes (the gateway).
 *
 * Without the two variables, or with a PC that is no IPv4 address, the list is passed on as it is.
 *
 * The decoder: a V4L2 driver may allocate more buffers than were asked for, and ours does for HEVC. The client has a
 * picture for each buffer it asked for only; one buffer more and its stream stops after the first pictures. ioctl()
 * here answers a request for decoded-picture buffers with at most the number asked for. The driver keeps the rest,
 * which are never queued; it needs no minimum queued.
 *
 * The pictures: the client hands each of its pictures to SteamVR's compositor with ImportDmabuf(), whose handle comes
 * with one reference, takes a second one with RefResource() and gives back one with UnrefResource() when it makes new
 * pictures. So the compositor kept all pictures of every decoder start, 121 MB each time, until the client ended.
 * RefResource() here answers the client's first call for a handle it has just imported without taking another
 * reference: the one it has from the import is the one it gives back. Every other call, and every call from another
 * library in the process, passes through.
 *
 * The client never tells the decoder how many pictures a second will come, and the driver, which sizes its clock and
 * its memory bandwidth from that number, then assumes 30. ioctl() here adds it, OQVR_LINK_HZ, each time the client has
 * set the format of the coded data (each new decoder session starts there). It is the one rate the headset offers the
 * PC, so the rate the PC streams at. Without the variable nothing is added.
 *
 * The wait for the first picture: the client takes a decoder that has given nothing back for 800 ms for stuck and
 * resets it, which it must: a decoder that hangs would otherwise leave the last picture up for good. But it counts from
 * the decoder's set-up and looks when it has just queued a picture. A PC that first has to start SteamVR sends its first
 * picture seconds later, so the client reset an idle decoder with that picture, the key frame, in it, and the stream
 * began with a stall. Until the new decoder has given something back on both queues, clock_gettime() here leaves the
 * wait for the first picture out of the time the client reads just after it has queued one, so the 800 ms count from the
 * first picture. Past them the client reads the real time and resets as before. No other reading changes.
 *
 * The controllers, with OQVR_LINK_CONTROLLERS=touch: here they are Steam Frame controllers, the type the client has
 * inputs for, and on the PC they are to be the Touch controllers they are. The client reads a controller's properties
 * in one go to describe it to the PC. Where it does (known by the order of the properties), the model number and the
 * controller type read here are a Quest 2 Touch controller's, once our driver has agreed to pack that controller's
 * components as the PC reads a Touch controller's (a debug request to it, OVRD_TOUCH_PACK in Monado's driver). Every
 * other reading, by the client or by a library, is SteamVR's own. If the order is another one, or the driver does not
 * agree, nothing is changed and the PC gets Steam Frame controllers; one line says so.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <ifaddrs.h>
#include <linux/videodev2.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

/* The netmask (host byte order) of the smallest network that holds both addresses. */
static uint32_t common_mask(uint32_t a, uint32_t b)
{
	uint32_t mask = 0xffffffffu;

	while ((a & mask) != (b & mask))
		mask <<= 1;
	return mask;
}

static int prefix(uint32_t mask)
{
	return __builtin_popcount(mask);
}

int getifaddrs(struct ifaddrs **list)
{
	static int (*next)(struct ifaddrs **);
	static int said;
	const char *dev = getenv("OQVR_LINK_DEV"), *pc_text = getenv("OQVR_LINK_PC");
	struct in_addr pc;
	int rc;

	if (!next)
		next = (int (*)(struct ifaddrs **))dlsym(RTLD_NEXT, "getifaddrs");
	if (!next) {
		errno = ENOSYS;
		return -1;
	}
	rc = next(list);
	if (rc != 0 || !dev || !pc_text || inet_pton(AF_INET, pc_text, &pc) != 1)
		return rc;

	for (struct ifaddrs *i = *list; i; i = i->ifa_next) {
		/* Hidden by a missing address, which every reader must expect; the list itself stays freeifaddrs()'s. */
		if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || strcmp(i->ifa_name, dev) != 0) {
			i->ifa_addr = NULL;
			continue;
		}
		if (!i->ifa_netmask)
			continue;

		struct sockaddr_in *own = (struct sockaddr_in *)i->ifa_addr;
		struct sockaddr_in *net = (struct sockaddr_in *)i->ifa_netmask;
		uint32_t have = ntohl(net->sin_addr.s_addr);
		uint32_t show = have & common_mask(ntohl(own->sin_addr.s_addr), ntohl(pc.s_addr));
		char text[INET_ADDRSTRLEN];

		net->sin_addr.s_addr = htonl(show);
		if (!said && inet_ntop(AF_INET, &own->sin_addr, text, sizeof(text))) {
			said = 1;
			fprintf(stderr, "oqvr-linknet: PC %s: %s %s/%d shown as /%d\n", pc_text, dev, text, prefix(have),
				prefix(show));
		}
	}
	return rc;
}

/* Tells the decoder behind fd the stream's rate; said when the answer differs from the last one. */
static void tell_rate(int (*next)(int, unsigned long, ...), int fd)
{
	static int last = -1;
	const char *text = getenv("OQVR_LINK_HZ");
	struct v4l2_streamparm parm = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE};
	unsigned long hz;
	char *end;
	int err;

	if (!text)
		return;
	hz = strtoul(text, &end, 10);
	if (end == text || *end || hz == 0 || hz > UINT32_MAX) {
		err = EINVAL;
	} else {
		parm.parm.output.timeperframe.numerator = 1;
		parm.parm.output.timeperframe.denominator = (uint32_t)hz;
		err = next(fd, VIDIOC_S_PARM, &parm) == 0 ? 0 : errno;
	}
	if (err == last)
		return;
	last = err;
	if (err)
		fprintf(stderr, "oqvr-linknet: decoder: not told the rate, %s/s: %s; it assumes 30\n", text,
			strerror(err));
	else
		fprintf(stderr, "oqvr-linknet: decoder: told %lu pictures/s\n", hz);
}

/* The client's own limits, as its log gives them: it asks the PC for a key frame, then resets the decoder. */
#define STUCK_ASK_NS 300000000ll
#define STUCK_RESET_NS 800000000ll

/* A decoder from its set-up until it has given something back on both queues; times in ns, 0: not yet. */
static struct {
	bool on;
	int fd;
	int64_t set_up, first, coded, picture;
} fresh;
static pthread_mutex_t fresh_lock = PTHREAD_MUTEX_INITIALIZER;
/* This thread has just queued coded data: its next reading of the clock is the client's look at the decoder. */
static __thread bool queued;

static int real_clock(clockid_t id, struct timespec *t)
{
	static int (*next)(clockid_t, struct timespec *);

	if (!next)
		next = (int (*)(clockid_t, struct timespec *))dlsym(RTLD_NEXT, "clock_gettime");
	if (!next) {
		errno = ENOSYS;
		return -1;
	}
	return next(id, t);
}

static int64_t to_ns(const struct timespec *t)
{
	return t->tv_sec * 1000000000ll + t->tv_nsec;
}

static int64_t raw_now(void)
{
	struct timespec t = {0};

	real_clock(CLOCK_MONOTONIC_RAW, &t);
	return to_ns(&t);
}

int clock_gettime(clockid_t id, struct timespec *t)
{
	int rc = real_clock(id, t);
	int64_t now, since, wait;

	if (!queued || id != CLOCK_MONOTONIC_RAW || rc != 0)
		return rc;
	queued = false;
	now = to_ns(t);
	pthread_mutex_lock(&fresh_lock);
	if (fresh.on) {
		/* How long the decoder has really given nothing back: on the slower queue, from the first picture. */
		since = fresh.coded < fresh.picture ? fresh.coded : fresh.picture;
		since = now - (since > fresh.first ? since : fresh.first);
		wait = fresh.first - fresh.set_up;
		/* While the real time cannot cause a reset, the client may ask for a key frame by it. */
		if (since <= (now - fresh.set_up > STUCK_RESET_NS ? STUCK_RESET_NS : STUCK_ASK_NS)) {
			t->tv_sec = (now - wait) / 1000000000ll;
			t->tv_nsec = (now - wait) % 1000000000ll;
		}
	}
	pthread_mutex_unlock(&fresh_lock);
	return rc;
}

/* A new decoder session: the client sets the coded data's format once in each. */
static void fresh_start(int fd)
{
	pthread_mutex_lock(&fresh_lock);
	fresh.on = true;
	fresh.fd = fd;
	fresh.set_up = raw_now();
	fresh.first = fresh.coded = fresh.picture = 0;
	pthread_mutex_unlock(&fresh_lock);
}

/* Before a buffer is asked back: the client has noted what came back earlier, so once both queues gave, it is over. */
static void fresh_check(int fd)
{
	pthread_mutex_lock(&fresh_lock);
	if (fresh.on && fresh.fd == fd && fresh.coded && fresh.picture)
		fresh.on = false;
	pthread_mutex_unlock(&fresh_lock);
}

/* After a call the decoder took: coded data queued, a buffer given back, or the picture queue started. */
static void fresh_note(int fd, unsigned long request, uint32_t type)
{
	bool coded = type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, picture = type == V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	int64_t late = 0;

	pthread_mutex_lock(&fresh_lock);
	if (fresh.on && fresh.fd == fd) {
		int64_t now = raw_now();

		if (request == VIDIOC_QBUF && coded) {
			queued = true;
			if (!fresh.first) {
				fresh.first = now;
				late = now - fresh.set_up;
			}
		} else if (request == VIDIOC_DQBUF && coded) {
			fresh.coded = now;
		} else if (request != VIDIOC_QBUF && picture) {
			fresh.picture = now;
		}
	}
	pthread_mutex_unlock(&fresh_lock);
	if (late > STUCK_ASK_NS)
		fprintf(stderr, "oqvr-linknet: decoder: first picture %.2f s after its set-up; the wait is not taken for a stall\n",
			(double)late / 1e9);
}

int ioctl(int fd, unsigned long request, ...)
{
	static int (*next)(int, unsigned long, ...);
	struct v4l2_requestbuffers *rb;
	uint32_t asked;
	va_list ap;
	void *arg;
	int rc;

	va_start(ap, request);
	arg = va_arg(ap, void *);
	va_end(ap);
	if (!next)
		next = (int (*)(int, unsigned long, ...))dlsym(RTLD_NEXT, "ioctl");
	if (!next) {
		errno = ENOSYS;
		return -1;
	}
	if (request == VIDIOC_S_FMT && arg) {
		rc = next(fd, request, arg);
		if (rc == 0 && ((struct v4l2_format *)arg)->type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE) {
			tell_rate(next, fd);
			fresh_start(fd);
		}
		return rc;
	}
	if ((request == VIDIOC_QBUF || request == VIDIOC_DQBUF || request == VIDIOC_STREAMON) && arg) {
		if (request == VIDIOC_DQBUF)
			fresh_check(fd);
		rc = next(fd, request, arg);
		if (rc == 0)
			fresh_note(fd, request, request == VIDIOC_STREAMON ? *(uint32_t *)arg :
				   ((struct v4l2_buffer *)arg)->type);
		return rc;
	}
	if (request != VIDIOC_REQBUFS || !arg)
		return next(fd, request, arg);

	rb = arg;
	asked = rb->count;
	rc = next(fd, request, arg);
	if (rc == 0 && asked && rb->count > asked && rb->type == V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE) {
		fprintf(stderr, "oqvr-linknet: decoder: %u picture buffers for %u asked, shown as %u\n", rb->count, asked,
			asked);
		rb->count = asked;
	}
	return rc;
}

/* openvr.h, IVRIPCResourceManagerClient: the places of two of its functions in the object's table. */
#define SHARED_INTERFACE "IVRIPCResourceManagerClient_004"
#define SLOT_REF 3
#define SLOT_IMPORT 7

typedef bool (*ref_fn)(void *self, uint64_t handle, uint64_t *ipc_handle);
typedef bool (*import_fn)(void *self, int app_type, void *attributes, uint64_t *handle);

static ref_fn next_ref;
static import_fn next_import;
/* Handles the client has imported and not yet asked a reference for; 0 is no handle. */
static uint64_t imported[64];
static pthread_mutex_t imported_lock = PTHREAD_MUTEX_INITIALIZER;

/* Whether a return address is in the client's own program, not in a library. */
static bool from_client(void *address)
{
	Dl_info at, program;

	return dladdr(address, &at) && dladdr((void *)getauxval(AT_ENTRY), &program) && at.dli_fbase == program.dli_fbase;
}

/* Replace one entry, FROM by TO, in the list; false if there is none. */
static bool imported_swap(uint64_t from, uint64_t to)
{
	bool found = false;

	pthread_mutex_lock(&imported_lock);
	for (size_t i = 0; i < sizeof(imported) / sizeof(imported[0]) && !found; i++) {
		if (imported[i] == from) {
			imported[i] = to;
			found = true;
		}
	}
	pthread_mutex_unlock(&imported_lock);
	return found;
}

static bool shared_import(void *self, int app_type, void *attributes, uint64_t *handle)
{
	bool ok = next_import(self, app_type, attributes, handle);

	/* With the list full the handle is not noted, and its picture is kept as without this library. */
	if (ok && handle && *handle && from_client(__builtin_return_address(0)))
		imported_swap(0, *handle);
	return ok;
}

static bool shared_ref(void *self, uint64_t handle, uint64_t *ipc_handle)
{
	static bool said;

	if (ipc_handle || !handle || !from_client(__builtin_return_address(0)) || !imported_swap(handle, 0))
		return next_ref(self, handle, ipc_handle);
	if (!said) {
		said = true;
		fprintf(stderr, "oqvr-linknet: pictures: one reference each, so the compositor frees them at a decoder reset\n");
	}
	return true;
}

static bool set_slot(void **slot, void *function)
{
	uintptr_t size = (uintptr_t)sysconf(_SC_PAGESIZE);
	void *page = (void *)((uintptr_t)slot & ~(size - 1));

	if (mprotect(page, size, PROT_READ | PROT_WRITE) != 0)
		return false;
	*slot = function;
	mprotect(page, size, PROT_READ);
	return true;
}

/* openvr.h, IVRSystem and IVRDebug: the places of the functions used, and the properties. */
#define SYSTEM_INTERFACE "IVRSystem_026"
#define SLOT_FLOAT 23
#define SLOT_INT32 24
#define SLOT_STRING 28
#define DEBUG_INTERFACE "IVRDebug_001"
#define SLOT_REQUEST 3
#define PROP_TRACKING_SYSTEM 1000
#define PROP_MODEL_NUMBER 1001
#define PROP_SERIAL_NUMBER 1002
#define PROP_MANUFACTURER 1005
#define PROP_INPUT_PROFILE 1037
#define PROP_ROLE_HINT 3007
#define PROP_CONTROLLER_TYPE 7000
#define PROP_IDENTIFY_FLOAT 11001
#define ERROR_TOO_SMALL 3

typedef float (*float_fn)(void *self, uint32_t device, int prop, int *error);
typedef int32_t (*int32_fn)(void *self, uint32_t device, int prop, int *error);
typedef uint32_t (*string_fn)(void *self, uint32_t device, int prop, char *value, uint32_t size, int *error);
typedef uint32_t (*request_fn)(void *self, uint32_t device, const char *request, char *answer, uint32_t size);

static float_fn next_float;
static string_fn next_string;
static void **debug;

/* How far this thread is in reading one device's properties; hand (1 left, 2 right) is set while Touch is answered. */
static __thread struct {
	uint32_t device;
	int last, step, hand;
} reading;

static void frame_said(const char *why)
{
	static bool said;

	if (!__atomic_exchange_n(&said, true, __ATOMIC_RELAXED))
		fprintf(stderr, "oqvr-linknet: controllers: %s: the PC gets Steam Frame controllers\n", why);
}

/* The hand of a controller of ours, 0 for every other device. */
static int hand_of(void *self, uint32_t device)
{
	char type[32] = "";
	int error = 0, role;

	next_string(self, device, PROP_CONTROLLER_TYPE, type, sizeof(type), &error);
	if (error || strcmp(type, "frame_controller") != 0)
		return 0;
	role = ((int32_fn)(*(void ***)self)[SLOT_INT32])(self, device, PROP_ROLE_HINT, &error);
	return !error && (role == 1 || role == 2) ? role : 0;
}

static bool packed(uint32_t device)
{
	char answer[16] = "";

	if (!debug)
		return false;
	((request_fn)(*(void ***)debug)[SLOT_REQUEST])(debug, device, "oqvr touch pack", answer, sizeof(answer));
	return strcmp(answer, "packed") == 0;
}

/* Notes that the client reads PROP of DEVICE. */
static void reading_note(void *self, uint32_t device, int prop)
{
	static const int order[] = { PROP_TRACKING_SYSTEM, PROP_SERIAL_NUMBER, PROP_MANUFACTURER, PROP_MODEL_NUMBER };
	int last = reading.last;

	if (device != reading.device) {
		reading.device = device;
		reading.step = reading.hand = last = 0;
	}
	/* The same one again: first its size, then its text. */
	if (prop == last)
		return;
	reading.last = prop;
	if (last == PROP_CONTROLLER_TYPE)
		reading.hand = 0;
	if (prop == PROP_CONTROLLER_TYPE && !reading.hand && (last == PROP_IDENTIFY_FLOAT || last == PROP_INPUT_PROFILE) &&
	    hand_of(self, device))
		frame_said("the client reads their properties in another order than expected, or the driver does not pack them");
	if (prop == order[0])
		reading.step = 0;
	if (reading.step < 4 && prop == order[reading.step])
		reading.step++;
	else
		reading.step = 0;
	if (reading.step == 4) {
		int hand = hand_of(self, device);

		reading.step = 0;
		reading.hand = hand && packed(device) ? hand : 0;
	}
}

static float system_float(void *self, uint32_t device, int prop, int *error)
{
	if (from_client(__builtin_return_address(0)))
		reading_note(self, device, prop);
	return next_float(self, device, prop, error);
}

static uint32_t system_string(void *self, uint32_t device, int prop, char *value, uint32_t size, int *error)
{
	static bool said;
	const char *text;
	uint32_t need;

	if (!from_client(__builtin_return_address(0)))
		return next_string(self, device, prop, value, size, error);
	reading_note(self, device, prop);
	if (!reading.hand || (prop != PROP_MODEL_NUMBER && prop != PROP_CONTROLLER_TYPE))
		return next_string(self, device, prop, value, size, error);

	text = prop == PROP_CONTROLLER_TYPE ? "oculus_touch" :
	       reading.hand == 1 ? "Oculus Quest2 (Left Controller)" : "Oculus Quest2 (Right Controller)";
	need = (uint32_t)strlen(text) + 1;
	if (error)
		*error = value && size >= need ? 0 : ERROR_TOO_SMALL;
	if (value && size >= need)
		memcpy(value, text, need);
	else if (value && size)
		value[0] = 0;
	if (prop == PROP_CONTROLLER_TYPE && !__atomic_exchange_n(&said, true, __ATOMIC_RELAXED))
		fprintf(stderr, "oqvr-linknet: controllers: the PC gets Touch controllers\n");
	return need;
}

/* Puts the two readings above in SteamVR's table. */
static void controllers_setup(void *(*next)(const char *, int *))
{
	static bool done;
	const char *wanted = getenv("OQVR_LINK_CONTROLLERS");
	void **object, **table;
	int none = 0;

	if (done || !wanted || strcmp(wanted, "touch") != 0)
		return;
	object = next(SYSTEM_INTERFACE, &none);
	if (!object)
		return;	/* not connected yet: at the next interface asked for */
	done = true;
	debug = next(DEBUG_INTERFACE, &none);
	table = *object;
	next_float = (float_fn)table[SLOT_FLOAT];
	next_string = (string_fn)table[SLOT_STRING];
	/* The float first: alone it only notes what is read. */
	if (!set_slot(&table[SLOT_FLOAT], (void *)system_float) || !set_slot(&table[SLOT_STRING], (void *)system_string))
		frame_said("SteamVR's table cannot be changed");
}

/* The client asks for its interfaces here; by then SteamVR's library, which holds the table, is loaded. */
void *VR_GetGenericInterface(const char *name, int *error)
{
	static void *(*next)(const char *, int *);
	static bool said;
	void *wanted, **shared, **table;
	int none = 0;

	if (!next)
		next = (void *(*)(const char *, int *))dlsym(RTLD_NEXT, "VR_GetGenericInterface");
	if (!next)
		return NULL;
	wanted = next(name, error);
	if (!wanted)
		return NULL;
	controllers_setup(next);

	shared = next(SHARED_INTERFACE, &none);
	table = shared ? *shared : NULL;
	if (table && table[SLOT_REF] == (void *)shared_ref)
		return wanted;
	if (table) {
		next_ref = (ref_fn)table[SLOT_REF];
		next_import = (import_fn)table[SLOT_IMPORT];
		/* The import first: without it noting handles, shared_ref() passes everything through. */
		if (set_slot(&table[SLOT_IMPORT], (void *)shared_import) && set_slot(&table[SLOT_REF], (void *)shared_ref))
			return wanted;
	}
	if (!said) {
		said = true;
		fprintf(stderr, "oqvr-linknet: pictures: %s %s: the compositor keeps the old pictures at every decoder reset\n",
			SHARED_INTERFACE, table ? "cannot be changed" : "not found");
	}
	return wanted;
}
