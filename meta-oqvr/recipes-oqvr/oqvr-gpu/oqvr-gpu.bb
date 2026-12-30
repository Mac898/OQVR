# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Bounded first-open and command-submission test for the Quest 2's Adreno 650 (msm render node)"
DESCRIPTION = "Opens the msm render node (which loads the GPU), reads its parameters and, with --write, submits one \
CP_MEM_WRITE packet and checks the words it stores. A test tool: deployed for the host to serve, not installed in \
the release root."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-gpu.c;beginline=1;endline=1;md5=c7b1c4aa6da6e09357a0c4ef85a8817e"

# Sources from userspace/oqvr-gpu/ of this repository. The msm uapi header (drm/msm_drm.h) comes from the
# toolchain's linux-libc-headers (6.18, the kernel's series; no patch of ours changes it) instead of a
# headers_install of the kernel tree.
FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/oqvr-gpu:"
SRC_URI = "file://oqvr-gpu.c"
S = "${UNPACKDIR}"

inherit oqvr-deploy

# One static binary: it runs from RAM on whatever root is up.
CFLAGS:append = " -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter"
LDFLAGS:append = " -static -Wl,--build-id=none"

do_compile() {
	${CC} ${CFLAGS} ${LDFLAGS} -o oqvr-gpu ${S}/oqvr-gpu.c
}

do_install() {
	install -D -m 0755 ${B}/oqvr-gpu ${D}${nonarch_libdir}/oqvr/bin/oqvr-gpu
}

FILES:${PN} = "${nonarch_libdir}/oqvr/bin/oqvr-gpu"
OQVR_DEPLOY_FILES = "${nonarch_libdir}/oqvr/bin/oqvr-gpu"
