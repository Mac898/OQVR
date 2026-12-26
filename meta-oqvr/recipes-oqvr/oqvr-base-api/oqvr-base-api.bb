# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The number of the interface between the root image and the application packages"
DESCRIPTION = "An empty package. OQVR_BASE_API goes up when a socket, a unit's profile or a kernel interface that \
the application packages use changes; a package that uses one depends on oqvr-base-api-NUMBER, so a package made \
for another number does not install."
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-3.0-or-later;md5=1c76c4cc354acaac30ed4d5eefea7245"

OQVR_BASE_API = "1"
PV = "${OQVR_BASE_API}"
INHIBIT_DEFAULT_DEPS = "1"
S = "${UNPACKDIR}"
inherit allarch

do_configure[noexec] = "1"
do_compile[noexec] = "1"
do_install[noexec] = "1"

PACKAGES = "${PN}"
ALLOW_EMPTY:${PN} = "1"
RPROVIDES:${PN} = "oqvr-base-api-${OQVR_BASE_API}"
