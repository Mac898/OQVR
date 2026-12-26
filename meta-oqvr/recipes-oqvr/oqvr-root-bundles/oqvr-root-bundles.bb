# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The packages under /opt/oqvr in the root image"
DESCRIPTION = "Depends on the packages of the root image's bundles (OQVR_ROOT_PACKAGES, each made by its own recipe \
with oqvr-bundle-package.inc) and lists the libraries they take from the image instead of their own copies."
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-3.0-or-later;md5=1c76c4cc354acaac30ed4d5eefea7245"

# Recipes whose package of the same name uses oqvr-bundle-package.inc. A local layer adds its own.
OQVR_ROOT_PACKAGES ?= "oqvr-wivrn"

INHIBIT_DEFAULT_DEPS = "1"
DEPENDS = "${OQVR_ROOT_PACKAGES}"
S = "${UNPACKDIR}"
B = "${WORKDIR}/build"

do_configure[noexec] = "1"
do_compile[noexec] = "1"
do_install() {
	r=${STAGING_DATADIR}/oqvr-bundles
	install -d ${D}${datadir}/oqvr
	for k in libc shared; do
		for p in ${OQVR_ROOT_PACKAGES}; do cat $r/$p.$k; done | LC_ALL=C sort
	done > ${B}/retired.txt
	[ -s ${B}/retired.txt ] || bbfatal "no bundle glibc found to retire"
	install -m 0644 ${B}/retired.txt ${D}${datadir}/oqvr/retired-bundle-libs.txt
}
do_install[cleandirs] = "${B}"

FILES:${PN} = "${datadir}/oqvr"
RDEPENDS:${PN} = "oqvr-ssh ${OQVR_ROOT_PACKAGES}"
