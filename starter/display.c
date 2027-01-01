// SPDX-License-Identifier: GPL-3.0-or-later
// The bootloader leaves the panel lit. Android's display driver takes that picture over, and neither closing the driver nor
// its shutdown switches the panel off before a first frame. So: one commit with the display on and no picture (black),
// as the driver makes for itself before a suspend, then one with the display off, the driver's ordinary way.
// The mode is not touched: the panel keeps the one the bootloader set.
#include "starter.h"
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int call(int fd, unsigned long req, void *arg)
{
	int r;

	do
		r = ioctl(fd, req, arg);
	while (r && (errno == EINTR || errno == EAGAIN));
	return r;
}

static uint32_t prop_id(int fd, uint32_t obj, uint32_t type, const char *name, uint64_t *val)
{
	uint32_t id[128];
	uint64_t v[128];
	struct drm_mode_obj_get_properties g = { .props_ptr = (uintptr_t)id, .prop_values_ptr = (uintptr_t)v,
						 .count_props = 128, .obj_id = obj, .obj_type = type };

	if (call(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &g))
		return 0;
	for (uint32_t i = 0; i < g.count_props && i < 128; i++) {
		struct drm_mode_get_property p = { .prop_id = id[i] };

		if (!call(fd, DRM_IOCTL_MODE_GETPROPERTY, &p) && !strcmp(p.name, name)) {
			if (val)
				*val = v[i];
			return id[i];
		}
	}
	return 0;
}

static const char *commit(int fd, const uint32_t *objs, const uint32_t *props, const uint64_t *vals, uint32_t n)
{
	const uint32_t count[2] = { 1, 1 };
	struct drm_mode_atomic a = {
		.flags = DRM_MODE_ATOMIC_ALLOW_MODESET, .count_objs = n, .objs_ptr = (uintptr_t)objs,
		.count_props_ptr = (uintptr_t)count, .props_ptr = (uintptr_t)props, .prop_values_ptr = (uintptr_t)vals };

	return call(fd, DRM_IOCTL_MODE_ATOMIC, &a) ? strerror(errno) : NULL;
}

const char *display_off(void)
{
	static char why[160];
	uint32_t crtcs[16], conns[16], crtc = 0, conn = 0;
	struct drm_mode_card_res res = { .crtc_id_ptr = (uintptr_t)crtcs, .connector_id_ptr = (uintptr_t)conns,
					 .count_crtcs = 16, .count_connectors = 16 };
	struct drm_set_client_cap cap = { DRM_CLIENT_CAP_ATOMIC, 1 };
	int fd = open(P("/dev/dri/card0"), O_RDWR | O_CLOEXEC);
	uint32_t p_active, p_crtc;
	uint64_t on = 1;
	const char *e;

#ifdef STARTER_TEST
	if (getenv("STARTER_ROOT"))
		return NULL;
#endif
	if (fd < 0)
		return "the display driver cannot be opened";
	if (call(fd, DRM_IOCTL_SET_CLIENT_CAP, &cap) || call(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) {
		close(fd);
		return "the display driver does not answer";
	}
	for (uint32_t i = 0; i < res.count_crtcs && i < 16 && !crtc; i++)
		if (prop_id(fd, crtcs[i], DRM_MODE_OBJECT_CRTC, "ACTIVE", &on) && on)
			crtc = crtcs[i];
	if (!crtc) {
		close(fd);
		say("display: off already");
		return NULL;
	}
	for (uint32_t i = 0; i < res.count_connectors && i < 16; i++) {
		struct drm_mode_modeinfo one;
		// room for one mode: a request with none would probe the panel again
		struct drm_mode_get_connector c = { .connector_id = conns[i], .count_modes = 1, .modes_ptr = (uintptr_t)&one };

		if (call(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || c.connection != 1)
			continue;
		if (!conn || c.connector_type == DRM_MODE_CONNECTOR_DSI)
			conn = conns[i];
		if (c.connector_type == DRM_MODE_CONNECTOR_DSI)
			break;
	}
	p_active = prop_id(fd, crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", NULL);
	p_crtc = conn ? prop_id(fd, conn, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", NULL) : 0;
	if (!p_crtc) {
		close(fd);
		return "the display driver shows no panel";
	}
	e = commit(fd, (uint32_t[]){ conn, crtc }, (uint32_t[]){ p_crtc, p_active }, (uint64_t[]){ crtc, 1 }, 2);
	if (e) {
		snprintf(why, sizeof why, "the black frame failed: %s", e);
		close(fd);
		return why;
	}
	usleep(100000);                                 // several frames: the bootloader's picture is let go after the first
	e = commit(fd, (uint32_t[]){ crtc }, (uint32_t[]){ p_active }, (uint64_t[]){ 0 }, 1);
	if (e)
		snprintf(why, sizeof why, "the display does not go off: %s", e);
	else if (!prop_id(fd, crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", &on) || on)
		e = "", snprintf(why, sizeof why, "the display says it is still on");
	close(fd);
	return e ? why : NULL;
}
