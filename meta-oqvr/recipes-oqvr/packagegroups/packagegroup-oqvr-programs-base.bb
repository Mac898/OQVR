# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "What the release's programs need of the root image"
DESCRIPTION = "The programs (oqvr-program-list) are packages in a folder of the headset's storage and bring only files of their \
own there: every library, font and tool they depend on is in the root image. The image's build installs the programs' packages \
over its own package list as a trial, so a dependency missing here stops it."
LICENSE = "GPL-3.0-or-later"

# Arch-specific: some of the packages below are renamed per soname (allarch packagegroups cannot depend on those).
PACKAGE_ARCH = "${TUNE_PKGARCH}"
inherit packagegroup

RDEPENDS:${PN} = " \
    oqvr-base-api \
    glibc \
    libgcc \
    libstdc++ \
    vulkan-loader \
    oqvr-openxr-loader \
    oqvr-opencv \
    oqvr-ceres \
    tbb \
    fmt \
    ${@'oqvr-ht-models' if d.getVar('OQVR_HANDS') == '1' else ''} \
    ${@'packagegroup-oqvr-steamlink util-linux-chrt util-linux-taskset util-linux-uclampset coreutils-stdbuf python3-core python3-io libsdl2' if d.getVar('OQVR_STEAMLINK') == '1' else ''} \
    ${@'dav1d alsa-lib dbus-lib libinput libudev libxkbcommon ttf-dejavu-sans ttf-dejavu-sans-mono xkeyboard-config' if d.getVar('OQVR_WAYVR') == '1' else ''} \
"
