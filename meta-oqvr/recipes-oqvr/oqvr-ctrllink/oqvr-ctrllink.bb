# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Touch controller tool for the Quest 2 syncboss link"
DESCRIPTION = "Wakes the paired controllers, decodes their reports, reads their calibration and programs their \
LED timing over the mainline syncboss driver's character device."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-ctrllink.c;beginline=1;endline=1;md5=c7b1c4aa6da6e09357a0c4ef85a8817e"

# Sources from the same repository as the layer (userspace/oqvr-ctrllink/); their checksums are in the task hash.
FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/oqvr-ctrllink:"
SRC_URI = "file://oqvr-ctrllink.c file://ctrllink_proto.h"
S = "${UNPACKDIR}"

inherit oqvr-deploy

# One static binary, as userspace/oqvr-ctrllink/in-container.sh builds it, so the image carries a single path.
CFLAGS:append = " -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter"
LDFLAGS:append = " -static -Wl,--build-id=none"

do_compile() {
	${CC} ${CFLAGS} ${LDFLAGS} -I${S} -o oqvr-ctrllink ${S}/oqvr-ctrllink.c -lm
}

do_install() {
	install -D -m 0755 ${B}/oqvr-ctrllink ${D}/opt/oqvr/bin/oqvr-ctrllink
}

FILES:${PN} = "/opt/oqvr/bin/oqvr-ctrllink"
OQVR_DEPLOY_FILES = "/opt/oqvr/bin/oqvr-ctrllink"
