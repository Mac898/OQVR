# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The WiVRn streaming client for the headset and the wv bundle"
DESCRIPTION = "Upstream WiVRn at SRCREV_wivrn with userspace/wivrn/patches/series applied, built as a native Linux \
OpenXR application (V4L2 decoder for venus/iris, FFmpeg software fallback, ALSA audio). Every CMake FetchContent \
source is a pinned SRC_URI handed to CMake by FETCHCONTENT_SOURCE_DIR_*; libktx and Boost stay bundled (static), the \
OpenXR loader is the system's (oqvr-openxr-loader, the same release). Deploys wv.tar.xz: the client, the decoder \
benchmark, amixer and the run scripts, the monado bundle's Vulkan loader, Turnip, glibc, OpenCV and Ceres, and the \
rest of the library closure of the client and of Monado's service (oqvr-monado-service, the client's OpenXR runtime \
over IPC) from this build."
HOMEPAGE = "https://github.com/WiVRn/WiVRn"
LICENSE = "GPL-3.0-only & Apache-2.0 & MIT & BSL-1.0 & OFL-1.1 & LGPL-2.1-or-later"
LIC_FILES_CHKSUM = "file://COPYING;md5=1ebbd3e34237af26da5dc08a4e440464 \
                    file://LICENSE-OFL-1.1;md5=9b9d97c72a232b7715f2aed4bf4a4d45"

SRC_URI = "git://github.com/WiVRn/WiVRn.git;protocol=https;branch=master;name=wivrn \
    https://github.com/boostorg/boost/releases/download/boost-1.89.0/boost-1.89.0-cmake.tar.xz;name=boost;subdir=fc/boost \
    https://github.com/simdjson/simdjson/archive/refs/tags/v4.2.2.tar.gz;name=simdjson;subdir=fc/simdjson;downloadfilename=simdjson-4.2.2.tar.gz \
    https://github.com/spnda/fastgltf/archive/refs/tags/v0.9.0.tar.gz;name=fastgltf;subdir=fc/fastgltf;downloadfilename=fastgltf-0.9.0.tar.gz \
    https://github.com/g-truc/glm/releases/download/1.0.2/glm-1.0.2.zip;name=glm;subdir=fc/glm \
    https://github.com/gabime/spdlog/archive/refs/tags/v1.16.0.tar.gz;name=spdlog;subdir=fc/spdlog;downloadfilename=spdlog-1.16.0.tar.gz \
    https://github.com/nothings/stb/archive/013ac3beddff3dbffafd5177e7972067cd2b5083.zip;name=stb;subdir=fc/stb;downloadfilename=stb-013ac3be.zip \
    https://github.com/KhronosGroup/KTX-Software/archive/refs/tags/v4.4.2.tar.gz;name=libktx;subdir=fc/libktx;downloadfilename=KTX-Software-4.4.2.tar.gz \
    https://github.com/epezent/implot/releases/download/v1.0/implot-v1.0.tar.gz;name=implot;subdir=fc/implot \
    https://github.com/ocornut/imgui/archive/refs/tags/v1.92.9.tar.gz;name=imgui;subdir=fc/imgui;downloadfilename=imgui-1.92.9.tar.gz \
    https://github.com/uni-algo/uni-algo/archive/v1.2.0.tar.gz;name=unialgo;subdir=fc/uni-algo;downloadfilename=uni-algo-1.2.0.tar.gz \
    https://github.com/skypjack/entt/archive/refs/tags/v4.0.0.tar.gz;name=entt;subdir=fc/entt;downloadfilename=entt-4.0.0.tar.gz \
    https://github.com/KhronosGroup/SPIRV-Reflect/archive/refs/tags/vulkan-sdk-1.4.328.1.tar.gz;name=spirvreflect;subdir=fc/spirv-reflect;downloadfilename=SPIRV-Reflect-1.4.328.1.tar.gz \
    https://registry.npmjs.com/@webxr-input-profiles/assets/-/assets-1.0.20.tgz;name=webxr;unpack=0;downloadfilename=webxr-input-profiles-assets-1.0.20.tgz \
    file://oqvr-wv-decbench.c;subdir=oqvr file://oqvr-wv-run;subdir=oqvr file://oqvr-vol;subdir=oqvr \
    file://fonts.conf;subdir=oqvr \
"
SRCREV_wivrn = "b0c05813fec30edaca338ece79ab9910999dff87"
SRCREV_FORMAT = "wivrn"
# The sha256 of every FetchContent source is the one WiVRn's CMakeLists.txt pins (URL_HASH).
SRC_URI[boost.sha256sum] = "67acec02d0d118b5de9eb441f5fb707b3a1cdd884be00ca24b9a73c995511f74"
SRC_URI[simdjson.sha256sum] = "3efae22cb41f83299fe0b2e8a187af543d3dda93abbb910586f897df670f9eaa"
SRC_URI[fastgltf.sha256sum] = "0bb564e127b14c22f062db50f89381dd2e0a20dbaf4987ca138a4ae8728712f9"
SRC_URI[glm.sha256sum] = "77fff075c5ab0caf076fade41558c5458d9a242aba2b2076bb72008bdb51a35e"
SRC_URI[spdlog.sha256sum] = "8741753e488a78dd0d0024c980e1fb5b5c85888447e309d9cb9d949bdb52aa3e"
SRC_URI[stb.sha256sum] = "b7f476902bbef1b30f8ecc2d9d95c459c32302c8b559d09b589b5955463b7af8"
SRC_URI[libktx.sha256sum] = "9412cb45045a503005acd47d98f9e8b47154634a50b4df21e17a1dfa8971d323"
SRC_URI[implot.sha256sum] = "20ca14d5a46f36a650746096c74eba8bea99c9432cd3c877343b96b17a6ae566"
SRC_URI[imgui.sha256sum] = "af97ed649182c39314320514a672b82008ab462b9293fe23d37b30bfa5d05519"
SRC_URI[unialgo.sha256sum] = "f2a1539cd8635bc6088d05144a73ecfe7b4d74ee0361fabed6f87f9f19e74ca9"
SRC_URI[entt.sha256sum] = "32a2ff2c72cb047dfd57306006ef238820b70da7c6ce4e7e8a507ac63365212e"
# The controller models' assets, the hash cmake/GenerateAssets.cmake expects; taken from the source tree there.
SRC_URI[webxr.sha256sum] = "30df2a2268220fc0d0e034bed1550aabdd7a2500573c5216f64fc70d59c3d91e"
SRC_URI[spirvreflect.sha256sum] = "77f4b5b5630d960d7c17e39ddd5bf2e7dd62e6d8da24259ed14ca5b59783ea35"
PV = "26.11"
# GitHub release archives, checked by sha256 (the ones the upstream build pins).
INSANE_SKIP += "src-uri-bad"
S = "${UNPACKDIR}/${BB_GIT_DEFAULT_DESTSUFFIX}"
FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/wivrn:${OQVR_TOP}/userspace/wivrn/patches:"
OQVR_SERIES_DIRS = "userspace/wivrn/patches"
OQVR_REV = "5"
inherit oqvr-program oqvr-series
OQVR_WIVRN_SERIES := "${@oqvr_series(d, 'userspace/wivrn/patches')}"
SRC_URI += "${@' '.join('file://' + p for p in d.getVar('OQVR_WIVRN_SERIES').split())}"
PATCHTOOL = "git"
# The version the client reports: `git describe` of the commit, plus the series.
OQVR_WIVRN_DESC ?= "v26.11-quest2"
OQVR_WIVRN_COMMIT ?= "${SRCREV_wivrn}"

DEPENDS = "vulkan-loader vulkan-headers openssl fontconfig freetype harfbuzz curl alsa-lib alsa-utils libdrm \
    oqvr-ffmpeg oqvr-openxr-loader ttf-dejavu glslang-native spirv-tools-native librsvg-native gettext-native util-linux-native \
    oqvr-ktx-native python3-native"
do_compile[depends] += "oqvr-monado:do_deploy"

inherit cmake pkgconfig python3native oqvr-bundle oqvr-deploy

EXTRA_OECMAKE = "-DCMAKE_BUILD_TYPE=Release -DFETCHCONTENT_QUIET=ON \
    -DGIT_DESC=${OQVR_WIVRN_DESC} -DGIT_COMMIT=${OQVR_WIVRN_COMMIT} -DENABLE_COLOURED_OUTPUT=OFF \
    -DWIVRN_BUILD_CLIENT=ON -DWIVRN_BUILD_SERVER=OFF -DWIVRN_BUILD_SERVER_LIBRARY=OFF \
    -DWIVRN_BUILD_DASHBOARD=OFF -DWIVRN_BUILD_WIVRNCTL=OFF -DWIVRN_BUILD_DISSECTOR=OFF -DWIVRN_BUILD_TEST=OFF \
    -DWIVRN_USE_V4L2=ON -DWIVRN_FFMPEG_FALLBACK=ON -DWIVRN_USE_PIPEWIRE=OFF -DWIVRN_USE_ALSA=ON \
    -DWIVRN_USE_SYSTEM_OPENXR=ON -DWIVRN_USE_SYSTEM_LIBKTX=OFF -DWIVRN_USE_SYSTEM_BOOST=OFF \
    -DWIVRN_USE_SYSTEM_FREETYPE=ON -DWIVRN_OPENXR_MANIFEST_TYPE=absolute"
# The FetchContent sources sit beside S, outside the distro's prefix maps: Boost.URL's source locations would name
# the build machine's paths.
OQVR_FC_PREFIX_MAP = "-ffile-prefix-map=${UNPACKDIR}/fc=${TARGET_DBGSRC_DIR}/fc"
CFLAGS:append = " ${OQVR_FC_PREFIX_MAP}"
CXXFLAGS:append = " ${OQVR_FC_PREFIX_MAP}"
export PKG_CONFIG_PATH = "${STAGING_LIBDIR}/oqvr-ffmpeg/lib/pkgconfig"

# The FetchContent dependencies (WiVRn's own patches for imgui applied as its PATCH_COMMAND would, since a
# FETCHCONTENT_SOURCE_DIR skips it) and their source directories in CMake's initial cache.
OQVR_WIVRN_FC = "boost simdjson fastgltf glm spdlog stb libktx implot imgui uni-algo entt spirv-reflect"
oqvr_wivrn_fc_dir() {
	set -- ${UNPACKDIR}/fc/$1/*
	[ $# = 1 ] && [ -d "$1" ] || bbfatal "fc: not one directory in fc/$1"
	echo "$1"
}
do_patch[postfuncs] += "oqvr_wivrn_imgui"
oqvr_wivrn_imgui() {
	d=$(oqvr_wivrn_fc_dir imgui)
	[ -f $d/.oqvr-patched ] && return 0
	for p in ${S}/patches/imgui/*; do
		(cd $d && patch -p1 --forward --batch --fuzz=0 < $p) || bbfatal "imgui: $p does not apply"
	done
	touch $d/.oqvr-patched
}
do_configure:prepend() {
	cp ${UNPACKDIR}/webxr-input-profiles-assets-1.0.20.tgz ${S}/@webxr-input-profiles-1.0.20.tgz
	: > ${WORKDIR}/site-file.cmake
	for n in ${OQVR_WIVRN_FC}; do
		u=$(echo $n | tr a-z A-Z)
		echo "set(FETCHCONTENT_SOURCE_DIR_$u \"$(oqvr_wivrn_fc_dir $n)\" CACHE PATH \"\")" >> ${WORKDIR}/site-file.cmake
	done
	echo "set(KTX \"${STAGING_BINDIR_NATIVE}/ktx\" CACHE FILEPATH \"\")" >> ${WORKDIR}/site-file.cmake
}

# Files the bundle takes from the monado bundle, byte for byte. bin/oqvr-xrtest: Monado's own OpenXR test client (its
# shaders compiled in), which `oqvr-steamvr xrtest` runs as a client of the running service.
OQVR_WV_FROM_MONADO = "lib/ld-linux-aarch64.so.1 lib/libc.so.6 lib/libm.so.6 lib/libdrm.so.2 lib/libz.so.1 \
    lib/libvulkan_freedreno.so lib/libvulkan.so.1 lib/libstdc++.so.6 lib/libgcc_s.so.1 bin/oqvr-cam-ctl bin/oqvr-xrtest"

do_compile:append() {
	o=${UNPACKDIR}/oqvr
	ff=${STAGING_LIBDIR}/oqvr-ffmpeg
	b=${B}/bundle/wv
	rm -rf ${B}/bundle ${B}/monado
	install -d $b/bin $b/lib $b/share/fonts $b/share/wivrn ${B}/monado
	xz -dc ${DEPLOY_DIR_IMAGE}/oqvr-monado/monado.tar.xz | tar -x -C ${B}/monado
	(cd ${B}/monado && sha256sum -c --quiet monado/SHA256SUMS)
	install -m 0755 ${B}/bin/wivrn $b/bin/wivrn-client
	${STRIP} --strip-all $b/bin/wivrn-client
	${CC} ${CFLAGS} -std=gnu11 -Wall -Wextra -Werror -I$ff/include ${LDFLAGS} -o $b/bin/oqvr-wv-decbench \
		$o/oqvr-wv-decbench.c -L$ff/lib -lavcodec -lswscale -lavutil -lpthread
	${STRIP} --strip-all $b/bin/oqvr-wv-decbench
	cp -rL ${B}/client/share/wivrn/assets $b/share/wivrn/assets
	cp -rL ${B}/client/share/locale $b/share/locale
	for f in libavcodec.so.61 libavutil.so.59 libswscale.so.8; do
		install -m 0755 $(readlink -f $ff/lib/$f) $b/lib/$f
		${STRIP} --strip-unneeded $b/lib/$f
	done
	install -m 0755 ${STAGING_BINDIR}/amixer $b/bin/amixer
	${STRIP} --strip-all $b/bin/amixer
	cp -r ${STAGING_DATADIR}/alsa $b/share/alsa
	rm -rf $b/share/alsa/ucm2 $b/share/alsa/topology $b/share/alsa/init
	for f in ${OQVR_WV_FROM_MONADO}; do
		install -m 0755 ${B}/monado/monado/$f $b/$f
	done
	# The rest of the closure: the monado bundle's libraries first (OpenCV and Ceres for the service), then this
	# build's sysroot (the OpenXR loader among them); glibc's other libraries are the same glibc build as the monado
	# bundle's libc.so.6 (both from the distro's glibc). The service (oqvr-monado-service) runs on this bundle's
	# libraries (oqvr-wv-run), so what it needs counts too, but for its own libraries in the monado bundle's svc/lib.
	cmp -s $b/lib/libc.so.6 $(readlink -f ${STAGING_BASELIBDIR}/libc.so.6) || \
		bbnote "libc.so.6: the bundle's is stripped; the sysroot's is the same build with debug information"
	m=${B}/monado/monado
	added=1
	while [ $added = 1 ]; do
		added=0
		for f in $b/bin/wivrn-client $b/bin/amixer $b/bin/oqvr-xrtest $b/lib/*.so* $m/svc/bin/* $m/svc/lib/*.so; do
			for n in $(${READELF} -d $f | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
				[ -f $b/lib/$n ] && continue
				[ -f $m/svc/lib/$n ] && continue
				src=""
				for dd in $m/lib ${STAGING_LIBDIR} ${STAGING_BASELIBDIR}; do
					[ -e $dd/$n ] && { src=$(readlink -f $dd/$n); break; }
				done
				[ -n "$src" ] || bbfatal "$f needs $n, not in the sysroot"
				install -m 0755 $src $b/lib/$n
				${STRIP} --remove-section=.comment --remove-section=.note --strip-unneeded $b/lib/$n
				added=1
			done
		done
	done
	install -m 0644 ${STAGING_DATADIR}/fonts/truetype/DejaVuSans.ttf $b/share/fonts/
	install -m 0644 $o/fonts.conf $b/share/fonts.conf
	# The bundle runs from /tmp/oqvr/wv (the lobby links it there), so its Vulkan manifest names absolute paths. The
	# OpenXR manifest is the service's (oqvr-wv-run).
	printf '{\n    "file_format_version": "1.0.1",\n    "ICD": {\n        "library_path": "/tmp/oqvr/wv/lib/libvulkan_freedreno.so",\n        "api_version": "1.4.363"\n    }\n}\n' \
		> $b/share/turnip_icd.json
	install -m 0755 $o/oqvr-wv-run $o/oqvr-vol $b/bin/
	find $b/share -type f -exec chmod 644 {} +
	find $b/share -type d -exec chmod 755 {} +
	chmod 755 $b/bin/* $b/lib/*
	[ -f $b/lib/libopenxr_loader.so.1 ] || bbfatal "the client does not link the OpenXR loader"
	! ${READELF} -d $b/lib/libopenxr_loader.so.1 | grep -q 'libX11' || bbfatal "the OpenXR loader links X11"
	{
		echo "wv bundle: the WiVRn client (native Linux OpenXR app; V4L2 venus/iris decoder, FFmpeg software"
		echo "fallback), an IPC client of Monado's service through the Khronos OpenXR loader; aarch64 glibc"
		echo "wivrn_commit ${OQVR_WIVRN_COMMIT} (${OQVR_WIVRN_DESC})"
		echo "patches:"
		(cd ${UNPACKDIR} && for p in ${OQVR_WIVRN_SERIES}; do sha256sum $p; done | sed 's/^/  /')
		echo "monado bundle SHA256SUMS $(sha256sum ${B}/monado/monado/SHA256SUMS | cut -d' ' -f1)"
		grep -E '^monado_commit ' ${B}/monado/monado/BUILD-INFO.txt
		echo "ffmpeg 7.1.2: h264, hevc decoders only; ktx tool 4.4.2"
		echo "openxr loader $(pkg-config --modversion openxr) (oqvr-openxr-loader)"
		echo "audio: ALSA backend; amixer from alsa-utils $(pkg-config --modversion alsa)"
		echo "build meta-oqvr (${DISTRO} ${DISTRO_VERSION}, ${TARGET_SYS}); gcc $(${CC} -dumpversion)"
		echo "files:"
		(cd $b && find bin lib share -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum | sed 's/^/  /')
		echo "run: see bin/oqvr-wv-run (from /tmp)"
	} > $b/BUILD-INFO.txt
	(cd ${B}/bundle && find wv -type f ! -name SHA256SUMS -print0 | LC_ALL=C sort -z | xargs -0 sha256sum) > ${B}/SHA256SUMS.wv
	mv ${B}/SHA256SUMS.wv $b/SHA256SUMS
	oqvr_bundle_tar ${B}/bundle wv ${B}/oqvr-wv.tar.xz
}

# The package: the bundle's tree in the root image, sharing its OpenCV, Ceres and OpenXR loader (ONNX Runtime with hand
# tracking, OQVR_HANDS). Turnip is oqvr-turnip's file there, the same bytes.
OQVR_BUNDLE_TAR = "oqvr-wv.tar.xz"
OQVR_BUNDLE_SHARED = "oqvr-opencv oqvr-ceres oqvr-openxr-loader${@' oqvr-onnxruntime' if d.getVar('OQVR_HANDS') == '1' else ''}"
OQVR_BUNDLE_OTHERS = "oqvr-turnip:wv/lib/libvulkan_freedreno.so"
require recipes-oqvr/oqvr-root-bundles/oqvr-bundle-package.inc
do_install[depends] += "oqvr-turnip:do_deploy"
do_install() {
	xzcat ${DEPLOY_DIR_IMAGE}/oqvr-turnip/turnip.tar.xz | tar -xO turnip/lib/libvulkan_freedreno.so |
		cmp - ${B}/bundle/wv/lib/libvulkan_freedreno.so || bbfatal "the bundle's Turnip is not oqvr-turnip's"
	oqvr_bundle_install
}
RDEPENDS:${PN} += "oqvr-base-api-1"

OQVR_DEPLOY_FILES = "oqvr-wv.tar.xz"
# The series are this project's own, kept as git format-patch files; they carry no Upstream-Status tag.
ERROR_QA:remove = "patch-status"
WARN_QA:remove = "patch-status"

# One heavy C++ compile at a time (oqvr.conf OQVR_HEAVY_CXX_LOCK).
do_compile[lockfiles] += "${OQVR_HEAVY_CXX_LOCK}"
