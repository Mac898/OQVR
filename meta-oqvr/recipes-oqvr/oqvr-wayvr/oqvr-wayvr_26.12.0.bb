# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "WayVR (wlx-overlay-s): an OpenXR overlay with its own Wayland compositor for apps in VR"
DESCRIPTION = "Upstream WayVR at its release tag, built as an OpenXR overlay client of the Monado service: the \
watch, keyboard and dashboard, and windows for the Wayland (and, with xwayland-satellite, X11) apps it starts itself. \
Built without OpenVR, desktop capture (X11, Wayland screencopy, PipeWire), OSC and speech-to-text: the headset has no \
desktop. oqvr-wayvr starts it beside a running service (userspace/wayvr)."
HOMEPAGE = "https://github.com/wayvr-org/wayvr"
# WayVR is GPL-3.0-only; the rest are the licences of the crates linked into this build (cargo metadata of the
# feature set below; for dual-licensed crates either choice is among them).
LICENSE = "GPL-3.0-only & MIT & Apache-2.0 & ISC & BSD-2-Clause & BSD-3-Clause & Zlib & MPL-2.0 & 0BSD & \
    Unicode-3.0 & CDLA-Permissive-2.0 & CC0-1.0 & Apache-2.0-with-LLVM-exception"
LIC_FILES_CHKSUM = "file://LICENSE;md5=1ebbd3e34237af26da5dc08a4e440464"

# The git dependencies of Cargo.lock: cargo_common's do_configure points cargo at these checkouts by repository URL
# (name = the crate, destsuffix = its directory). The OpenVR and X11 ones are not built here, but cargo reads every
# package of the lock file.
SRC_URI = "git://github.com/wayvr-org/wayvr.git;protocol=https;nobranch=1;tag=v${PV};name=wayvr \
    git://github.com/Smithay/smithay.git;protocol=https;nobranch=1;name=smithay;destsuffix=smithay \
    git://github.com/wayvr-org/libmonado-rs.git;protocol=https;nobranch=1;name=libmonado;destsuffix=libmonado \
    git://github.com/galister/ovr_overlay_oyasumi;protocol=https;nobranch=1;name=ovr_overlay;destsuffix=ovr_overlay \
    git://github.com/galister/rxscreen.git;protocol=https;nobranch=1;name=rxscreen;destsuffix=rxscreen \
    file://oqvr-wayvr;subdir=oqvr file://oqvr-wayvr.service;subdir=oqvr file://oqvr-open.c;subdir=oqvr \
    file://oqvr-wayvr-show.c;subdir=oqvr file://oqvr-wayvr-show.service;subdir=oqvr file://conf.d/50-headset.yaml;subdir=oqvr \
"
SRCREV_wayvr = "e6502bfea0f178454eb39526d12f928fac012dc5"
SRCREV_smithay = "0d66849533b475c40c0c461ec182d0f939424452"
SRCREV_libmonado = "6f66b26930c24a8a2fc57ddcd85704784894c750"
SRCREV_ovr_overlay = "3b7d24cee24aa2b1ad7dffc5d5c8568508049bdd"
SRCREV_rxscreen = "7197e1de6622b65859e6f2060b5750185e0dad2a"
SRCREV_FORMAT = "wayvr"
S = "${UNPACKDIR}/${BB_GIT_DEFAULT_DESTSUFFIX}"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/wayvr:${OQVR_TOP}/userspace/wayvr/patches:"
OQVR_SERIES_DIRS = "userspace/wayvr/patches"
inherit oqvr-series
OQVR_WAYVR_SERIES := "${@oqvr_series(d, 'userspace/wayvr/patches')}"
SRC_URI += "${@' '.join('file://' + p for p in d.getVar('OQVR_WAYVR_SERIES').split())}"
PATCHTOOL = "git"

# Every crates.io package of Cargo.lock, by checksum (`bitbake -c update_crates oqvr-wayvr` regenerates it).
require ${BPN}-crates.inc

inherit cargo cargo-update-recipe-crates pkgconfig deploy

# The workspace's lock file is at the top; the binary is the wayvr package.
CARGO_SRC_DIR = "wayvr"
CARGO_LOCK_PATH = "${S}/Cargo.lock"
# Headset features: the OpenXR backend only (WayVR's compositor for its own apps is always built). The defaults add
# openvr, osc, wayland and x11 (desktop capture, PipeWire) and whisper (speech-to-text through whisper.cpp).
CARGO_BUILD_FLAGS:append = " --no-default-features --features openxr"

# The shaders are compiled at build time by build scripts that run on the build machine: shaderc from the native
# sysroot instead of a source build of glslang and SPIRV-Tools.
export SHADERC_LIB_DIR = "${STAGING_LIBDIR_NATIVE}"

# libopenxr_loader (linked), libinput and udev (input devices for its apps' seat), libxkbcommon (keymaps), D-Bus
# (notifications), ALSA (UI sounds, off unless asked for), dav1d (AVIF images in the UI).
DEPENDS = "shaderc-native oqvr-openxr-loader libinput udev libxkbcommon dbus alsa-lib dav1d"

do_compile:append() {
	for p in oqvr-open oqvr-wayvr-show; do
		${CC} ${CFLAGS} -ffile-prefix-map=${UNPACKDIR}=${TARGET_DBGSRC_DIR} -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Werror ${LDFLAGS} -o ${B}/$p ${UNPACKDIR}/oqvr/$p.c
	done
}

do_install() {
	install -D -m 0755 ${B}/target/${CARGO_TARGET_SUBDIR}/wayvr ${D}${bindir}/wayvr
	install -D -m 0755 ${UNPACKDIR}/oqvr/oqvr-wayvr ${D}${bindir}/oqvr-wayvr
	install -m 0755 ${B}/oqvr-open ${B}/oqvr-wayvr-show ${D}${bindir}/
	install -D -m 0644 ${UNPACKDIR}/oqvr/oqvr-wayvr.service ${D}${systemd_system_unitdir}/oqvr-wayvr.service
	install -m 0644 ${UNPACKDIR}/oqvr/oqvr-wayvr-show.service ${D}${systemd_system_unitdir}/
	install -D -m 0644 ${UNPACKDIR}/oqvr/conf.d/50-headset.yaml ${D}${datadir}/oqvr-wayvr/conf.d/50-headset.yaml
}

# The unit belongs to the root image: a package of its own, so that the program's package brings no systemd.
PACKAGES =+ "${PN}-units"
FILES:${PN}-units = "${systemd_system_unitdir}"
RDEPENDS:${PN}-units = "${PN} oqvr-units systemd"

# Nothing to deploy but the record of its series (oqvr-series).
do_deploy() {
	:
}
addtask deploy after do_compile before do_build

# Loaded at run time, not linked: Vulkan (ash), fonts for the UI (fontdb reads /usr/share/fonts). Turnip and the
# Vulkan loader come from the WiVRn bundle (oqvr-wayvr's library path), as the service's do. The keyboard layouts, which
# libxkbcommon reads: without them WayVR's Wayland server does not start, and nothing answers its command socket.
RDEPENDS:${PN} = "oqvr-wivrn oqvr-base-api-1 ttf-dejavu-sans ttf-dejavu-sans-mono xkeyboard-config"

# The patches are this project's own, kept as git format-patch files; they carry no Upstream-Status tag.
ERROR_QA:remove = "patch-status"
WARN_QA:remove = "patch-status"
