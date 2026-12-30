# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "V4L2 stateful video decoder test tool for the Quest 2 (venus)"
DESCRIPTION = "Decodes H.264 and HEVC elementary streams through the V4L2 memory-to-memory decoder, with MD5 and \
timing output. The test bundle's streams (userspace/oqvr-vdec/build.sh bundle) are made on the build host by its \
ffmpeg and stay there; this recipe builds the binary."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-vdec.c;beginline=1;endline=1;md5=c7b1c4aa6da6e09357a0c4ef85a8817e"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/oqvr-vdec:"
SRC_URI = "file://oqvr-vdec.c"
S = "${UNPACKDIR}"

inherit oqvr-deploy

CFLAGS:append = " -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter"
LDFLAGS:append = " -static -Wl,--build-id=none"

do_compile() {
	${CC} ${CFLAGS} ${LDFLAGS} -o oqvr-vdec ${S}/oqvr-vdec.c
}

do_install() {
	install -D -m 0755 ${B}/oqvr-vdec ${D}${nonarch_libdir}/oqvr/bin/oqvr-vdec
}

FILES:${PN} = "${nonarch_libdir}/oqvr/bin/oqvr-vdec"
OQVR_DEPLOY_FILES = "${nonarch_libdir}/oqvr/bin/oqvr-vdec"
