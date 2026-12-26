# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Turnip with Wayland and X11 window surfaces, the games image's Vulkan driver"
DESCRIPTION = "Mesa's Turnip at the commit and patches of oqvr-turnip (the bundle the root image runs), built with \
the Wayland and X11 platforms: the game's desktop window (DXVK's swapchain through Wine's Wayland driver, in WayVR's \
compositor) needs VK_KHR_wayland_surface, and the X11 one (Xwayland, the fallback) VK_KHR_xlib_surface; the bundle's \
driver, built without window systems, has neither. Installed as the system's Vulkan driver of the games image (an ICD \
manifest in the loader's search path); the root image keeps the bundle."
FILESEXTRAPATHS:prepend := "${THISDIR}/../../recipes-oqvr/oqvr-turnip/oqvr-turnip:"
require recipes-oqvr/oqvr-turnip/oqvr-turnip-src.inc
LICENSE = "MIT & LGPL-2.1-or-later"
DEPENDS += "wayland wayland-native wayland-protocols libx11 libxcb libxshmfence libxrandr xorgproto"

inherit meson pkgconfig python3native features_check
REQUIRED_DISTRO_FEATURES = "wayland x11 vulkan"

python () {
    if d.getVar('OQVR_GAMES') != '1':
        raise bb.parse.SkipRecipe('the games image is off (OQVR_GAMES != 1)')
}

# As oqvr-turnip, but the Wayland and X11 platforms (and the xmlconfig drirc it pulls in off), no test shim.
MESON_BUILDTYPE = "release"
FULL_OPTIMIZATION = "-O3 ${DEBUG_LEVELFLAG}"
EXTRA_OEMESON = "-Db_ndebug=true \
    -Dvulkan-drivers=freedreno -Dfreedreno-kmds=msm -Dgallium-drivers= -Dplatforms=wayland,x11 \
    -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Degl=disabled -Dglx=disabled -Dgbm=disabled \
    -Dglvnd=disabled -Dllvm=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled \
    -Dzstd=disabled -Dzlib=enabled -Dshader-cache=disabled -Dexpat=disabled -Dxmlconfig=disabled \
    -Dvulkan-layers= -Dvideo-codecs= -Ddisplay-info=disabled -Dspirv-tools=disabled -Dperfetto=false \
    -Dvulkan-beta=false -Dbuild-tests=false -Dtools= \
    -Dtu-build-id=${SRCREV}"

do_compile() {
	ninja -v ${PARALLEL_MAKE} src/freedreno/vulkan/libvulkan_freedreno.so
}

do_install() {
	install -D -m 0755 ${B}/src/freedreno/vulkan/libvulkan_freedreno.so ${D}${libdir}/libvulkan_freedreno.so
	hv=$(sed -n 's/^#define VK_HEADER_VERSION \([0-9]*\)$/\1/p' ${S}/include/vulkan/vulkan_core.h)
	install -d ${D}${datadir}/vulkan/icd.d
	printf '{\n    "file_format_version": "1.0.1",\n    "ICD": {\n        "library_path": "%s",\n        "api_version": "%s"\n    }\n}\n' \
		${libdir}/libvulkan_freedreno.so 1.4.$hv > ${D}${datadir}/vulkan/icd.d/freedreno_icd.aarch64.json
	chmod 0644 ${D}${datadir}/vulkan/icd.d/freedreno_icd.aarch64.json
}

FILES:${PN} = "${libdir}/libvulkan_freedreno.so ${datadir}/vulkan/icd.d"
# The driver is loaded by the Vulkan loader, not linked: its unversioned .so is not a development file.
FILES_SOLIBSDEV = ""
RRECOMMENDS:${PN} = "vulkan-loader"
