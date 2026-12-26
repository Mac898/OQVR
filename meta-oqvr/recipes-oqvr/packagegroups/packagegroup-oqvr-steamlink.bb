# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Steam Link on the headset: its launcher, Monado's SteamVR driver, the libraries a user's arm64 SteamVR links or opens, the shell its scripts need, a test client"
DESCRIPTION = "In the root image when OQVR_STEAMLINK is 1 (default off). SteamVR itself is never part of the image: \
each user brings their own arm64 copy, kept outside the root and mounted read-only at run time; \
meta-oqvr/scripts/oqvr-needed-check checks that its programs find every library they link here. No X server or GL \
driver comes with these libraries: they are there to be linked. PipeWire (with the modules and plugins of Steam \
Link's own instance) and WirePlumber: its sound. bash: SteamVR starts its compositor \
(and Steam Link's client scripts) through #!/bin/bash scripts; it does not become /bin/sh (recipes-extended/bash)."
LICENSE = "GPL-3.0-or-later"

# Arch-specific: the libraries below are renamed per soname (allarch packagegroups cannot depend on those).
PACKAGE_ARCH = "${TUNE_PKGARCH}"
inherit packagegroup
# Two packages: ${PN}-apps, the programs and what they need; ${PN}, the root image's: those and the launcher's units.
PACKAGES = "${PN} ${PN}-apps"

RDEPENDS:${PN} = "${PN}-apps oqvr-steamlink-units"
RDEPENDS:${PN}-apps = " \
    oqvr-steamlink \
    oqvr-monado-steamvr \
    oqvr-hellovr \
    oqvr-steamlink-libs \
    bash \
    glibc \
    libgcc \
    libstdc++ \
    libsdl2 \
    libpulse \
    libpipewire \
    pipewire \
    pipewire-modules-access \
    pipewire-modules-adapter \
    pipewire-modules-client-node \
    pipewire-modules-link-factory \
    pipewire-modules-metadata \
    pipewire-modules-protocol-native \
    pipewire-modules-session-manager \
    pipewire-modules-spa-node-factory \
    pipewire-spa-plugins-alsa \
    pipewire-spa-plugins-audioconvert \
    pipewire-spa-plugins-support \
    wireplumber \
    libx11 \
    libx11-xcb \
    libxcb \
    libxcb-randr \
    libgl-mesa \
    libegl-mesa \
    libdrm \
    zlib \
    util-linux-libuuid \
    libsystemd \
    libcap \
"
