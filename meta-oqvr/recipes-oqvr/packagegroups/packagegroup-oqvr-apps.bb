# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The applications: Monado's service and tracking, the WiVRn client and its lobby, WayVR, Steam Link"
DESCRIPTION = "What the application root (oqvr-apps-image) holds. No units, no kernel module, nothing that brings the \
headset up, watches it or connects it: those are the root image's."
LICENSE = "GPL-3.0-or-later"

# Arch-specific: some of the packages below are renamed per soname (allarch packagegroups cannot depend on those).
PACKAGE_ARCH = "${TUNE_PKGARCH}"
inherit packagegroup

# The package with the SLAM add-on's tree. A local layer with settings of its own names its package.
OQVR_APPS_SLAM ?= "oqvr-basalt"

RDEPENDS:${PN} = " \
    base-files \
    base-passwd \
    busybox \
    oqvr-base-api \
    oqvr-monado-service \
    ${OQVR_APPS_SLAM} \
    oqvr-wivrn \
    oqvr-turnip \
    oqvr-lobby \
    ${@'oqvr-wayvr' if d.getVar('OQVR_WAYVR') == '1' else ''} \
    ${@'packagegroup-oqvr-steamlink-apps' if d.getVar('OQVR_STEAMLINK') == '1' else ''} \
"
