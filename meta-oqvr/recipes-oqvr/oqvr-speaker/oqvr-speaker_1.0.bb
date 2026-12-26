# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The Quest 2 speaker's limiters and sound tuning"
DESCRIPTION = "One library, loaded by the streaming client and, as a LADSPA plugin, by PipeWire's node of the sound \
card; and oqvr-speaker, its switch."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-speaker.c;beginline=1;endline=1;md5=c7b1c4aa6da6e09357a0c4ef85a8817e"

# Sources from userspace/sound/ of this repository. The control interface's header (sound/asound.h) comes from the
# toolchain's linux-libc-headers.
FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/sound:"
SRC_URI = "file://oqvr-speaker.c file://oqvr-speaker.h file://oqvr-speaker file://preset"
S = "${UNPACKDIR}"

CFLAGS:append = " -std=gnu11 -Wall -Wextra -Werror -fPIC -fvisibility=hidden"

do_compile() {
	${CC} ${CFLAGS} ${LDFLAGS} -shared -I${S} -o ${B}/oqvr-speaker.so ${S}/oqvr-speaker.c -lm
}

do_install() {
	install -D -m 0755 ${B}/oqvr-speaker.so ${D}${libdir}/ladspa/oqvr-speaker.so
	install -D -m 0755 ${S}/oqvr-speaker ${D}/usr/local/sbin/oqvr-speaker
	install -D -m 0644 ${S}/preset ${D}${datadir}/oqvr-speaker/preset
}

FILES:${PN} = "${libdir}/ladspa/oqvr-speaker.so /usr/local/sbin/oqvr-speaker ${datadir}/oqvr-speaker/preset"
RDEPENDS:${PN} = "pipewire-spa-plugins-filter-graph pipewire-spa-plugins-filter-graph-plugin-ladspa"
