# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Mesa's Turnip Vulkan driver for the Adreno 650 (msm) and the turnip bundle"
DESCRIPTION = "Turnip only, from the Mesa commit and with the Meson options of userspace/turnip/build.sh. Deploys \
turnip.tar.xz in that script's layout (the driver, the glibc, libdrm and zlib it runs on, an ICD manifest) and \
stages Mesa's Vulkan and DRM uapi headers for tools built against the same driver. Mesa's noop msm shim (a fake \
Adreno 650 for tests under qemu-user; it executes nothing) is deployed next to the bundle, not in it."
HOMEPAGE = "https://mesa3d.org"
# The recipe's output is the bundle: Mesa, and the glibc, libdrm and zlib it carries.
LICENSE = "MIT & LGPL-2.1-or-later & Zlib"
LIC_FILES_CHKSUM = "file://docs/license.rst;md5=ffe678546d4337b732cfd12262e6af11"

SRC_URI = "git://gitlab.freedesktop.org/mesa/mesa.git;protocol=https;branch=main"
SRCREV = "bffd91947efc1932da99aca69fc540d6d4201b0c"
PV = "26.3.0~devel+git"

DEPENDS = "libdrm zlib glslang-native bison-native flex-native \
           python3-mako-native python3-pyyaml-native python3-packaging-native"

inherit meson pkgconfig python3native oqvr-bundle oqvr-deploy

# userspace/turnip/build.sh's options: a release build (-O3) of Turnip alone (msm), no Gallium, GL, LLVM, WSI
# platforms or on-disk shader cache; zlib is required by freedreno; drm-shim builds the test shim.
MESON_BUILDTYPE = "release"
FULL_OPTIMIZATION = "-O3 ${DEBUG_LEVELFLAG}"
EXTRA_OEMESON = "-Db_ndebug=true \
    -Dvulkan-drivers=freedreno -Dfreedreno-kmds=msm -Dgallium-drivers= -Dplatforms= \
    -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Degl=disabled -Dglx=disabled -Dgbm=disabled \
    -Dglvnd=disabled -Dllvm=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled \
    -Dzstd=disabled -Dzlib=enabled -Dshader-cache=disabled -Dexpat=disabled -Dxmlconfig=disabled \
    -Dvulkan-layers= -Dvideo-codecs= -Ddisplay-info=disabled -Dspirv-tools=disabled -Dperfetto=false \
    -Dvulkan-beta=false -Dbuild-tests=false -Dtools=drm-shim \
    -Dtu-build-id=${SRCREV}"
# libstdc++ and libgcc linked in statically: the driver needs only glibc, libdrm and zlib.
LDFLAGS:append = " -static-libstdc++ -static-libgcc"
# The driver's info string names the commit (git-bffd91947e); Mesa's Python generators iterate sets and dicts.
export MESA_GIT_SHA1_OVERRIDE = "${SRCREV}"
export PYTHONHASHSEED = "0"

OQVR_BUNDLE_LIBS = "ld-linux-aarch64.so.1 libc.so.6 libm.so.6 libdrm.so.2 libz.so.1"

do_compile() {
	ninja -v ${PARALLEL_MAKE} src/freedreno/vulkan/libvulkan_freedreno.so \
		src/freedreno/drm-shim/libfreedreno_noop_drm_shim.so

	b=${B}/bundle/turnip
	rm -rf ${B}/bundle
	install -d $b/lib $b/share
	install -m 0755 ${B}/src/freedreno/vulkan/libvulkan_freedreno.so $b/lib/
	${STRIP} --strip-unneeded $b/lib/libvulkan_freedreno.so
	# From the sysroot, which keeps glibc's debug information: stripped as packaging strips shared libraries.
	for l in ${OQVR_BUNDLE_LIBS}; do
		f=${STAGING_BASELIBDIR}/$l
		[ -e $f ] || f=${STAGING_LIBDIR}/$l
		install -m 0755 $(readlink -f $f) $b/lib/$l
		${STRIP} --remove-section=.comment --remove-section=.note --strip-unneeded $b/lib/$l
	done
	oqvr_bundle_needed $b
	# The loader resolves a relative library_path against the manifest's directory.
	hv=$(sed -n 's/^#define VK_HEADER_VERSION \([0-9]*\)$/\1/p' ${S}/include/vulkan/vulkan_core.h)
	printf '{\n    "file_format_version": "1.0.1",\n    "ICD": {\n        "library_path": "%s",\n        "api_version": "%s"\n    }\n}\n' \
		../lib/libvulkan_freedreno.so 1.4.$hv > $b/share/turnip_icd.json
	chmod 0644 $b/share/turnip_icd.json
	glibc=$(printf '#include <features.h>\n__GLIBC__.__GLIBC_MINOR__\n' | ${CPP} -P - | tr -d ' ' | tail -n 1)
	{
		echo "turnip bundle: Mesa Turnip (freedreno Vulkan, msm only), aarch64 glibc"
		echo "mesa_commit ${SRCREV}"
		echo "mesa_version $(cat ${S}/VERSION)"
		echo "build meta-oqvr (${DISTRO} ${DISTRO_VERSION}, ${TARGET_SYS})"
		echo "gcc $(${CC} -dumpversion); glibc $glibc; libdrm $(pkg-config --modversion libdrm);" \
			"zlib $(pkg-config --modversion zlib); glslang $(glslangValidator --version | sed -n 's/^Glslang Version: //p')"
		echo "files:"
		(cd $b && find lib share -type f | LC_ALL=C sort | xargs sha256sum | sed 's/^/  /')
	} > $b/BUILD-INFO.txt
	oqvr_bundle_sums ${B}/bundle turnip
	oqvr_bundle_tar ${B}/bundle turnip ${B}/turnip.tar.xz
}

# Mesa's headers for tools built against this driver (vulkan/, vk_video/, drm-uapi/), in the sysroot only.
do_install() {
	install -d ${D}${includedir}/oqvr-turnip
	cp -R --no-preserve=ownership ${S}/include/vulkan ${S}/include/vk_video ${S}/include/drm-uapi \
		${D}${includedir}/oqvr-turnip/
}

# Nothing for the image: the bundle carries the driver.
PACKAGES = "${PN} ${PN}-dev"
ALLOW_EMPTY:${PN} = "1"
FILES:${PN}-dev = "${includedir}/oqvr-turnip"

OQVR_DEPLOY_FILES = "turnip.tar.xz src/freedreno/drm-shim/libfreedreno_noop_drm_shim.so"
