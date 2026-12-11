# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Tracking camera capture tool for the Quest 2 (V4L2 media controller)"
DESCRIPTION = "Captures frames from the four OV7251 tracking cameras through the camss media graph and streams them \
to the host."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-cam.c;beginline=1;endline=1;md5=c7b1c4aa6da6e09357a0c4ef85a8817e"

# Sources from userspace/oqvr-cam/ of this repository. The uapi headers (media.h, v4l2-subdev.h, videodev2.h) come
# from the toolchain's linux-libc-headers instead of a headers_install of the kernel tree.
FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/oqvr-cam:"
SRC_URI = "file://oqvr-cam.c file://oqvr_cam_proto.h"
S = "${UNPACKDIR}"

inherit oqvr-deploy

# One static binary, as userspace/oqvr-cam/build.sh builds it: the release root is not this distribution's yet.
CFLAGS:append = " -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter"
LDFLAGS:append = " -static -Wl,--build-id=none"

do_compile() {
	${CC} ${CFLAGS} ${LDFLAGS} -I${S} -o oqvr-cam ${S}/oqvr-cam.c
}

do_install() {
	install -D -m 0755 ${B}/oqvr-cam ${D}/opt/oqvr/bin/oqvr-cam
}

FILES:${PN} = "/opt/oqvr/bin/oqvr-cam"
OQVR_DEPLOY_FILES = "/opt/oqvr/bin/oqvr-cam"
