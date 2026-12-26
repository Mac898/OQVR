# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The Khronos OpenXR loader as a system library, for OpenXR applications linked against it"
DESCRIPTION = "libopenxr_loader.so.1, its headers and pkg-config file from the OpenXR-SDK release the WiVRn \
client bundles (the same archive and sha256). Applications that link the loader (WayVR) build against it; the loader \
finds the runtime through XR_RUNTIME_JSON. No API layers, no tests."
HOMEPAGE = "https://github.com/KhronosGroup/OpenXR-SDK"
# The loader is Apache-2.0; its bundled jsoncpp is MIT (or public domain).
LICENSE = "Apache-2.0 & MIT"
LIC_FILES_CHKSUM = "file://LICENSE;md5=3b83ef96387f14655fc854ddc3c6bd57"

SRC_URI = "https://github.com/KhronosGroup/OpenXR-SDK/archive/refs/tags/release-${PV}.tar.gz;downloadfilename=OpenXR-SDK-${PV}.tar.gz \
           file://0001-presentation-only-for-tests.patch"
SRC_URI[sha256sum] = "d45d12d71cbe381a6fc510ec95ec84a88fe30724674e63bb038dfc9a481d8885"
# GitHub release archives, checked by sha256 (the one the WiVRn recipe pins).
INSANE_SKIP += "src-uri-bad"
S = "${UNPACKDIR}/OpenXR-SDK-release-${PV}"

inherit cmake pkgconfig

# The bundled jsoncpp, so the loader needs nothing beyond the C++ runtime.
EXTRA_OECMAKE = "-DCMAKE_BUILD_TYPE=Release -DBUILD_LOADER=ON -DDYNAMIC_LOADER=ON -DBUILD_API_LAYERS=OFF \
    -DBUILD_TESTS=OFF -DBUILD_CONFORMANCE_TESTS=OFF -DBUILD_SDK_TESTS=OFF -DBUILD_WITH_SYSTEM_JSONCPP=OFF \
    -DBUILD_FORCE_GENERATION=OFF"

do_install:append() {
	# No windowing system: the loader must not pull X11 or Wayland libraries onto the image.
	for n in $(${READELF} -d ${D}${libdir}/libopenxr_loader.so.1 | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
		case $n in
		libX* | libxcb* | libwayland* | libGL* | libEGL*) bbfatal "the OpenXR loader links $n" ;;
		esac
	done
}
