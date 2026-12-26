# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The games image's contents: bs-arm64, Xwayland, Turnip, DepotDownloader and what GE-Proton and Valve's arm64 Steam client link"
DESCRIPTION = "Everything the games image (oqvr-games-image) holds besides the launcher's own files: bs-arm64's \
runtime and installer, the Vulkan and OpenXR loaders, Turnip with Wayland and X11 surfaces, Xwayland (the Steam \
client's window in WayVR), DepotDownloader; BusyBox (/bin/sh and the base commands of the scripts the units run: bash \
provides no sh here); the system libraries GE-Proton's Wine and its proton script (Python with \
ctypes) need beside its own (Wayland and EGL, ALSA, PulseAudio and PipeWire clients, udev, libusb, GnuTLS, FreeType, \
fontconfig, SDL2, D-Bus, X11 and Xrandr); and those Valve's arm64 Steam client and its web helper link that its own \
packages do not carry (SDL3, GTK 2, NSS, CUPS, AT-SPI, X11, GL/GBM), fonts and certificates. GE-Proton and the Steam \
client are never part of it (the launcher fetches them on the headset). Not in the list, open: libibus-1.0 \
(meta-gnome is not a layer of this build)."
LICENSE = "GPL-3.0-or-later"

PACKAGE_ARCH = "${TUNE_PKGARCH}"
inherit packagegroup features_check
REQUIRED_DISTRO_FEATURES = "wayland x11 vulkan"

python () {
    if d.getVar('OQVR_GAMES') != '1':
        raise bb.parse.SkipRecipe('the games image is off (OQVR_GAMES != 1)')
}

RDEPENDS:${PN} = " \
    bs-arm64 \
    bs-arm64-dxvk \
    depotdownloader \
    oqvr-turnip-wsi \
    vulkan-loader \
    oqvr-openxr-loader \
    xwayland \
    xkbcomp \
    xkeyboard-config \
    python3-modules \
    busybox \
    bash \
    ca-certificates \
    fontconfig-utils \
    liberation-fonts \
    glibc \
    libgcc \
    libstdc++ \
    wayland \
    libegl-mesa \
    libgbm \
    libdrm \
    alsa-lib \
    libpulse \
    libpipewire \
    libudev \
    libusb1 \
    gnutls \
    freetype \
    fontconfig \
    libsdl2 \
    libsdl3 \
    dbus-lib \
    libx11 \
    libx11-xcb \
    libxcb \
    libxext \
    libxi \
    libxtst \
    libxrandr \
    libxrender \
    libxfixes \
    libxcomposite \
    libxdamage \
    libxcursor \
    libxinerama \
    libxkbcommon \
    libxshmfence \
    libgl-mesa \
    gtk+ \
    gdk-pixbuf \
    glib-2.0 \
    pango \
    cairo \
    at-spi2-core \
    nss \
    nspr \
    cups-lib \
    expat \
    util-linux-libuuid \
    zlib \
"
