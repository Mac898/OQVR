# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Monado for the headset (quest2 driver, q2kms target) and the monado bundle"
DESCRIPTION = "Upstream Monado at SRCREV with userspace/monado/patches/series applied, built once as a service: \
monado-service with the quest2 driver, the q2kms target and the SLAM tracker (Basalt through VIT; OpenCV's and Ceres' \
shared libraries in the bundle), monado-ctl, the IPC client runtime every OpenXR application loads, and libmonado. \
Deploys monado.tar.xz (oqvr-xrtest and its run script, the Vulkan loader, the C++ runtime and the glibc, libdrm, zlib \
and Turnip of the turnip bundle, the service build under svc/), and stages the OpenXR and VIT headers for clients \
built against it. The package oqvr-monado-service (/opt/oqvr/monado-svc) is the headset's runtime: oqvr-wv-run \
starts it, through the WiVRn bundle's loader, libraries and Turnip, for the lobby and every other run. PACKAGECONFIG \
steamvr (on when OQVR_STEAMLINK is 1): Monado's SteamVR driver that is an IPC client of this monado-service, with the \
Vulkan layer that gives SteamVR's compositor a display at the size and refresh of Monado's views and hands each frame \
it presents to the driver, which shows it through this monado-service (driver direct mode stays in the driver, off), \
in the package oqvr-monado-steamvr (${OQVR_STEAMVR_DIR}). PACKAGECONFIG handtracking (on when OQVR_HANDS is 1): \
Mercury, Monado's camera hand tracker, and its ONNX Runtime (oqvr-onnxruntime) in the service build."
HOMEPAGE = "https://monado.freedesktop.org"
LICENSE = "BSL-1.0 & MIT & Apache-2.0 & BSD-3-Clause & LGPL-2.1-or-later & Zlib"
LIC_FILES_CHKSUM = "file://LICENSE;md5=b0d36f7583b5ee4517e9d2caa5e3a307"

SRC_URI = "git://gitlab.freedesktop.org/monado/monado.git;protocol=https;branch=main \
    file://xrtest/oqvr-xrtest.c;subdir=oqvr file://xrtest/oqvr_timecode.h;subdir=oqvr \
    file://xrtest/shaders/sky.vert;subdir=oqvr file://xrtest/shaders/sky.frag;subdir=oqvr \
    file://xrtest/oqvr-xrtest-run;subdir=oqvr file://oqvr-cam-ctl;subdir=oqvr \
"
SRCREV = "36a2284cc7b110bd010b2b7f7dc14b8cc2b6aaf1"
PV = "25.1"
FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/monado:${OQVR_TOP}/userspace/monado/patches:${OQVR_TOP}/userspace/monado/patches-debug:"
# The public series, in its order; a local layer may append more (OQVR_MONADO_PATCHES).
# OQVR_MONADO_DEBUG = "1" puts the debug series on top, for a build that looks into a fault; no release has it.
OQVR_SERIES_DIRS = "userspace/monado/patches userspace/monado/patches-debug"
OQVR_MONADO_DEBUG ?= "0"
OQVR_REV = "5"
inherit oqvr-program oqvr-series
OQVR_MONADO_SERIES := "${@oqvr_series(d, 'userspace/monado/patches')}"
OQVR_MONADO_DEBUG_SERIES := "${@oqvr_series(d, 'userspace/monado/patches-debug')}"
OQVR_MONADO_TAIL = "${@d.getVar('OQVR_MONADO_DEBUG_SERIES') if d.getVar('OQVR_MONADO_DEBUG') == '1' else ''}"
OQVR_MONADO_PATCHES ?= ""
SRC_URI += "${@' '.join('file://' + p for p in d.expand('${OQVR_MONADO_SERIES} ${OQVR_MONADO_PATCHES} ${OQVR_MONADO_TAIL}').split())}"
PATCHTOOL = "git"

DEPENDS = "vulkan-loader vulkan-headers libeigen udev zlib oqvr-ceres oqvr-opencv glslang-native python3-native"
do_compile[depends] += "oqvr-turnip:do_deploy"

inherit cmake pkgconfig python3native oqvr-bundle oqvr-deploy

# Mercury hand tracking (PACKAGECONFIG handtracking, on when OQVR_HANDS is 1, kas/oqvr.yml): ONNX Runtime on, the
# hand-tracking driver library built; the models are not part of this recipe or the image: the service package
# brings oqvr-ht-models, which fetches them on the headset when the user asks.
PACKAGECONFIG[handtracking] = ",,oqvr-onnxruntime"
PACKAGECONFIG:append = "${@' handtracking' if d.getVar('OQVR_HANDS') == '1' else ''}"
OQVR_MONADO_HT = "${@bb.utils.contains('PACKAGECONFIG', 'handtracking', '1', '0', d)}"
OQVR_ORT_DIR = "${STAGING_LIBDIR}/oqvr-onnxruntime"
OQVR_MONADO_ORT = "${@'-DXRT_HAVE_ONNXRUNTIME=ON -DONNXRuntime_LIBRARY=${OQVR_ORT_DIR}/lib/libonnxruntime.so \
    -DONNXRuntime_INCLUDE_DIR=${OQVR_ORT_DIR}/include/onnxruntime' if d.getVar('OQVR_MONADO_HT') == '1' \
    else '-DXRT_HAVE_ONNXRUNTIME=OFF'}"

# Every driver off but quest2 and simulated (and the hand-tracking driver with handtracking); no GUI, GL, X or
# Wayland; Ceres for the constellation tracker. The bundle and the SteamVR driver take the build trees' files: no
# build run paths (they would name OpenCV's and Ceres' directories in this build's sysroot).
OQVR_MONADO_DRIVERS_OFF = "ANDROID ARDUINO BLUBUR_S1 CONTACTGLOVE DAYDREAM DEPTHAI EUROC ${@'' if d.getVar('OQVR_MONADO_HT') == '1' else 'HANDTRACKING'} TWRAP HDK \
    HYDRA ILLIXR NS OHMD OPENGLOVES PSMV PSSENSE PSVR PSVR2 QWERTY REALSENSE REMOTE RIFT RIFT_SENSOR RIFT_S ROKID \
    STEAMVR_LIGHTHOUSE SURVIVE ULV2 ULV5 VF VIVE WMR XREAL_AIR SIMULAVR SOLARXR UVC"
OQVR_MONADO_COMMON = "-DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DBUILD_DOC=OFF -DXRT_BUILD_SAMPLES=OFF \
    -DXRT_MODULE_MONADO_CLI=OFF -DXRT_MODULE_MONADO_GUI=OFF -DXRT_MODULE_AUX_HTC=OFF -DXRT_MODULE_AUX_VIVE=OFF \
    -DXRT_MODULE_OPENVR_STATE_TRACKER=OFF -DXRT_FEATURE_OPENVR=OFF -DXRT_FEATURE_STEAMVR_PLUGIN=OFF \
    -DXRT_FEATURE_TRACING=OFF -DXRT_FEATURE_COLOR_LOG=OFF -DXRT_FEATURE_DEBUG_GUI=OFF \
    -DXRT_FEATURE_WINDOW_PEEK=OFF -DXRT_HAVE_SYSTEM_CJSON=OFF \
    -DXRT_HAVE_LIBUDEV=OFF -DXRT_HAVE_OPENGL=OFF -DXRT_HAVE_OPENGL_GLX=OFF -DXRT_HAVE_OPENGLES=OFF \
    -DXRT_HAVE_EGL=OFF -DXRT_HAVE_SDL2=OFF -DXRT_HAVE_XCB=OFF -DXRT_HAVE_XLIB=OFF -DXRT_HAVE_XRANDR=OFF \
    -DXRT_HAVE_WAYLAND=OFF -DXRT_HAVE_WAYLAND_DIRECT=OFF -DXRT_HAVE_DBUS=OFF -DXRT_HAVE_SYSTEMD=OFF \
    -DXRT_HAVE_LIBBSD=OFF -DXRT_HAVE_LIBUSB=OFF -DXRT_HAVE_HIDAPI=OFF \
    -DXRT_HAVE_GST=OFF -DXRT_HAVE_JPEG=OFF -DXRT_HAVE_BIGCERES=ON \
    -DCeres_DIR=${STAGING_LIBDIR}/oqvr-ceres/lib/cmake/Ceres \
    -DXRT_HAVE_TRACY=OFF -DXRT_HAVE_PERCETTO=OFF ${OQVR_MONADO_ORT} -DXRT_HAVE_BLUETOOTH=OFF \
    -DXRT_HAVE_LIBUVC=OFF -DXRT_HAVE_REALSENSE=OFF -DXRT_HAVE_OPENVR=OFF -DCMAKE_SKIP_BUILD_RPATH=ON \
    -DXRT_BUILD_DRIVER_SIMULATED=ON -DXRT_BUILD_DRIVER_QUEST2=ON \
    ${@' '.join('-DXRT_BUILD_DRIVER_%s=OFF' % x for x in d.getVar('OQVR_MONADO_DRIVERS_OFF').split())}"
# The service build (B): monado-service and the IPC client runtime, with the SLAM tracker (the lobby's 6DoF runs in
# the service), with unused sections dropped.
EXTRA_OECMAKE = "${OQVR_MONADO_COMMON} -DXRT_FEATURE_SERVICE=ON -DXRT_FEATURE_OPENXR=ON -DXRT_MODULE_IPC=ON \
    -DXRT_HAVE_OPENCV=ON -DXRT_FEATURE_SLAM=ON -DXRT_BUILD_DRIVER_V4L2=OFF \
    -DOpenCV_DIR=${STAGING_LIBDIR}/oqvr-opencv/lib/cmake/opencv4 \
    -DCMAKE_SHARED_LINKER_FLAGS='${LDFLAGS} -Wl,--gc-sections' -DCMAKE_EXE_LINKER_FLAGS='${LDFLAGS} -Wl,--gc-sections'"
# The SteamVR driver (PACKAGECONFIG steamvr, with Steam Link: OQVR_STEAMLINK, conf/distro/oqvr.conf): the service
# build's sources and options plus the SteamVR plugin, only its IPC client driver built. Driver and service speak one
# IPC protocol, so both come from this recipe run; the service build itself stays as it is.
PACKAGECONFIG[steamvr] = ",,"
PACKAGECONFIG:append = "${@' steamvr' if d.getVar('OQVR_STEAMLINK') == '1' else ''}"
OQVR_OVRD = "${@bb.utils.contains('PACKAGECONFIG', 'steamvr', '1', '0', d)}"
BOVRD = "${WORKDIR}/build-ovrd"
OQVR_STEAMVR_DIR = "${OQVR_PROGRAMS_DIR}/steamvr-monado-ipc"

do_configure() {
	cmake_do_configure > ${WORKDIR}/configure.log 2>&1 || { tail -n 40 ${WORKDIR}/configure.log; bbfatal "monado: configure failed"; }
	grep -qE "MODULE_CONSTELLATION_TRACKING: +ON" ${WORKDIR}/configure.log || bbfatal "monado: no constellation tracker"
	grep -qE "FEATURE_SLAM: +ON" ${WORKDIR}/configure.log || bbfatal "monado: no SLAM feature"
	grep -qE "FEATURE_SERVICE: +ON" ${WORKDIR}/configure.log || bbfatal "monado: the build has no service"
	if [ ${OQVR_MONADO_HT} = 1 ]; then
		grep -qE "MODULE_MERCURY_HANDTRACKING: +ON" ${WORKDIR}/configure.log || bbfatal "monado: no Mercury hand tracking"
		grep -qE "DRIVER_HANDTRACKING: +ON" ${WORKDIR}/configure.log || bbfatal "monado: no hand-tracking driver"
	fi
	rm -rf ${BOVRD}
	[ ${OQVR_OVRD} = 1 ] || return 0
	# The last -D of an option wins: the plugin on, everything else as in the service build.
	cmake ${OECMAKE_GENERATOR_ARGS} -S ${S} -B ${BOVRD} ${OECMAKE_ARGS} ${EXTRA_OECMAKE} -DXRT_FEATURE_STEAMVR_PLUGIN=ON \
		-Wno-dev > ${WORKDIR}/configure-ovrd.log 2>&1 \
		|| { tail -n 40 ${WORKDIR}/configure-ovrd.log; bbfatal "monado: SteamVR driver configure failed"; }
	grep -qE "FEATURE_STEAMVR_PLUGIN: +ON" ${WORKDIR}/configure-ovrd.log || bbfatal "monado: no SteamVR plugin in the driver build"
	grep -qE "FEATURE_SERVICE: +ON" ${WORKDIR}/configure-ovrd.log || bbfatal "monado: the driver build has no IPC"
}

OQVR_BUNDLE_FROM_TURNIP = "lib/ld-linux-aarch64.so.1 lib/libc.so.6 lib/libm.so.6 lib/libdrm.so.2 lib/libz.so.1 \
    lib/libvulkan_freedreno.so share/turnip_icd.json"

do_compile:append() {
	# The package's tree (oqvr-monado-service): the service's own install, so no build-tree run path.
	rm -rf ${B}/svc-root
	DESTDIR=${B}/svc-root cmake --install ${B} > ${WORKDIR}/install-svc.log 2>&1 \
		|| { tail -n 20 ${WORKDIR}/install-svc.log; bbfatal "monado: service install failed"; }
	if [ ${OQVR_OVRD} = 1 ]; then
		ninja -v ${PARALLEL_MAKE} -C ${BOVRD} driver_monado_ipc VkLayer_MONADO_steamvr_display
		[ -f ${BOVRD}/steamvr-monado-ipc/bin/linuxarm64/driver_monado_ipc.so ] || bbfatal "monado: no driver_monado_ipc.so"
		[ -f ${BOVRD}/steamvr-monado-ipc/bin/linuxarm64/libVkLayer_MONADO_steamvr_display.so ] &&
			[ -f ${BOVRD}/steamvr-monado-ipc/vulkan/explicit_layer.d/VkLayer_MONADO_steamvr_display.json ] \
			|| bbfatal "monado: no display layer or its manifest"
	fi

	# oqvr-xrtest: the sky shaders as a generated SPIR-V header, then the client.
	x=${UNPACKDIR}/oqvr/xrtest
	g=${B}/gen
	install -d $g
	glslangValidator -V --target-env vulkan1.0 --vn sky_vert_spv -o $g/v.h $x/shaders/sky.vert >/dev/null
	glslangValidator -V --target-env vulkan1.0 --vn sky_frag_spv -o $g/f.h $x/shaders/sky.frag >/dev/null
	{ echo "/* generated from shaders/sky.{vert,frag}; do not edit */"; echo "#pragma once"; cat $g/v.h $g/f.h; } \
		> $g/shaders_xr.h
	${CC} ${CFLAGS} -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers \
		-I$g -I${S}/src/external/openxr_includes ${LDFLAGS} -o ${B}/oqvr-xrtest $x/oqvr-xrtest.c -ldl -lm

	b=${B}/bundle/monado
	rm -rf ${B}/bundle ${B}/turnip
	install -d $b/bin $b/lib $b/share/monado ${B}/turnip
	xz -dc ${DEPLOY_DIR_IMAGE}/oqvr-turnip/turnip.tar.xz | tar -x -C ${B}/turnip
	(cd ${B}/turnip && sha256sum -c --quiet turnip/SHA256SUMS)
	for f in ${OQVR_BUNDLE_FROM_TURNIP}; do
		install -m 0755 ${B}/turnip/turnip/$f $b/$f
	done
	install -m 0755 ${B}/oqvr-xrtest $b/bin/oqvr-xrtest
	${STRIP} --strip-all $b/bin/oqvr-xrtest
	install -m 0755 $x/oqvr-xrtest-run $b/bin/oqvr-xrtest-run
	install -m 0755 ${UNPACKDIR}/oqvr/oqvr-cam-ctl $b/bin/oqvr-cam-ctl
	for l in libvulkan.so.1 libstdc++.so.6 libgcc_s.so.1; do
		f=${STAGING_LIBDIR}/$l
		[ -e $f ] || f=${STAGING_BASELIBDIR}/$l
		install -m 0755 $(readlink -f $f) $b/lib/$l
		${STRIP} --remove-section=.comment --remove-section=.note --strip-unneeded $b/lib/$l
	done
	install -d $b/svc/bin $b/svc/lib
	install -m 0755 ${B}/src/xrt/targets/service/monado-service ${B}/src/xrt/targets/ctl/monado-ctl $b/svc/bin/
	install -m 0755 ${B}/src/xrt/targets/openxr/libopenxr_monado.so ${B}/src/xrt/targets/libmonado/libmonado.so \
		$b/svc/lib/
	${STRIP} --strip-all $b/svc/bin/*
	${STRIP} --strip-unneeded $b/svc/lib/*.so
	# OpenCV's and Ceres' libraries that the service needs, and the ones they need, from their prefixes.
	added=1
	while [ $added = 1 ]; do
		added=0
		for f in $b/lib/*.so* $b/svc/bin/* $b/svc/lib/*.so; do
			for n in $(${READELF} -d $f | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
				[ -f $b/lib/$n ] && continue
				for dd in ${STAGING_LIBDIR}/oqvr-opencv/lib ${STAGING_LIBDIR}/oqvr-ceres/lib ${OQVR_ORT_DIR}/lib; do
					[ -e $dd/$n ] || continue
					install -m 0755 $(readlink -f $dd/$n) $b/lib/$n
					${STRIP} --remove-section=.comment --remove-section=.note --strip-unneeded $b/lib/$n
					added=1
					break
				done
			done
		done
	done
	ls $b/lib/libopencv_core.so.* $b/lib/libceres.so.* > /dev/null || bbfatal "monado: the service does not link OpenCV's and Ceres' shared libraries"
	# The OpenXR loader resolves a relative library_path against the manifest's directory: the IPC client runtime
	# (an application joins the bundle's monado-service with it).
	printf '{\n    "file_format_version": "1.0.0",\n    "runtime": {\n        "name": "Monado (service)",\n        "library_path": "../svc/lib/libopenxr_monado.so"\n    }\n}\n' \
		> $b/share/openxr_monado.json
	chmod 0644 $b/share/*.json
	for f in $b/bin/oqvr-xrtest $b/lib/*.so* $b/svc/bin/* $b/svc/lib/*.so; do
		for n in $(${READELF} -d $f | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
			[ -f $b/lib/$n ] || [ -f $b/svc/lib/$n ] || bbfatal "$f needs $n, not in the bundle"
		done
	done
	# Nothing this build made names a library path.
	for f in $b/bin/oqvr-xrtest $b/svc/bin/* $b/svc/lib/*.so; do
		! ${READELF} -d $f | grep -qE '\((RPATH|RUNPATH)\)' || bbfatal "$f has a run path"
	done
	{
		echo "monado bundle: Monado as a service (svc/: monado-service with SLAM, the quest2 driver and the q2kms" \
			"target, monado-ctl, the IPC client runtime, libmonado), oqvr-xrtest and Turnip, aarch64 glibc"
		echo "monado_commit ${SRCREV}"
		echo "patches:"
		(cd ${UNPACKDIR} && for p in ${OQVR_MONADO_SERIES} ${OQVR_MONADO_PATCHES} ${OQVR_MONADO_TAIL}; do sha256sum $p; done | sed 's/^/  /')
		echo "slam: XRT_FEATURE_SLAM=ON, OpenCV 4.10.0 shared; ceres 2.2.0 shared"
		[ ${OQVR_MONADO_HT} = 0 ] || echo "handtracking: Mercury, ONNX Runtime shared"
		grep -E '^(mesa_commit|build|gcc) ' ${B}/turnip/turnip/BUILD-INFO.txt | sed 's/^/turnip /'
		echo "vulkan-loader $(pkg-config --modversion vulkan)"
		echo "files:"
		(cd $b && find bin lib share svc -type f | LC_ALL=C sort | xargs sha256sum | sed 's/^/  /')
	} > $b/BUILD-INFO.txt
	(cd ${B}/bundle && find monado/bin monado/lib monado/share monado/svc monado/BUILD-INFO.txt -type f | LC_ALL=C sort \
		| xargs sha256sum) > ${B}/SHA256SUMS.monado
	mv ${B}/SHA256SUMS.monado $b/SHA256SUMS
	oqvr_bundle_tar ${B}/bundle monado ${B}/monado.tar.xz
}

# Headers for OpenXR and VIT clients built against this runtime, in the sysroot only; the service's package tree:
# monado-service, monado-ctl, the IPC client runtime and libmonado (for overlay applications) and the runtime's
# manifest for clients. No Vulkan manifest of its own: oqvr-wv-run starts the service with the environment of the
# client it serves, so both load the same Turnip (the WiVRn bundle's own manifest and driver).
OQVR_SVC_DIR = "${OQVR_PROGRAMS_DIR}/monado-svc"
do_install() {
	install -d ${D}${includedir}/oqvr-monado
	cp -R --no-preserve=ownership ${S}/src/external/openxr_includes ${S}/src/external/vit_includes \
		${D}${includedir}/oqvr-monado/
	o=${D}${OQVR_SVC_DIR}
	install -d $o/bin $o/lib $o/share
	for n in monado-service monado-ctl libopenxr_monado.so 'libmonado.so*'; do
		f=$(find ${B}/svc-root -name "$n" -type f)
		[ -n "$f" ] && [ $(echo "$f" | wc -l) = 1 ] || bbfatal "service install: not one file $n: $f"
		case $n in
		monado-*) install -m 0755 $f $o/bin/ ;;
		libopenxr_monado.so) install -m 0755 $f $o/lib/libopenxr_monado.so ;;
		*)
			so=$(${READELF} -d $f | sed -n 's/.*(SONAME).*\[\(.*\)\]/\1/p')
			[ -n "$so" ] || bbfatal "libmonado: no SONAME"
			install -m 0755 $f $o/lib/$so ;;
		esac
	done
	printf '{\n    "file_format_version": "1.0.0",\n    "runtime": {\n        "name": "Monado (service)",\n        "library_path": "%s/lib/libopenxr_monado.so"\n    }\n}\n' \
		${OQVR_SVC_DIR} > $o/share/openxr_monado.json
	chmod 0644 $o/share/openxr_monado.json
	[ ${OQVR_OVRD} = 1 ] || return 0
	# The SteamVR driver directory as the build lays it out (driver.vrdrivermanifest, resources/,
	# bin/linuxarm64/driver_monado_ipc.so); SteamVR finds it through openvrpaths.vrpath's external_drivers.
	v=${D}${OQVR_STEAMVR_DIR}
	install -d $v
	cp -R --no-preserve=ownership ${BOVRD}/steamvr-monado-ipc/. $v/
	find $v -type d -exec chmod 0755 {} +
	find $v -type f -exec chmod 0644 {} +
	chmod 0755 $v/bin/linuxarm64/driver_monado_ipc.so $v/bin/linuxarm64/libVkLayer_MONADO_steamvr_display.so
	for n in $(${READELF} -d $v/bin/linuxarm64/driver_monado_ipc.so | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
		# Loaded into vrserver: no window system or GL library of its own.
		case $n in
		libX* | libxcb* | libwayland* | libGL* | libEGL* | libSDL*) bbfatal "the SteamVR driver links $n" ;;
		esac
	done
	# The layer is loaded into SteamVR's programs through their Vulkan loader: the C library only.
	for n in $(${READELF} -d $v/bin/linuxarm64/libVkLayer_MONADO_steamvr_display.so | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
		case $n in
		libc.so.* | libpthread.so.* | ld-linux-aarch64.so.*) ;;
		*) bbfatal "the display layer links $n" ;;
		esac
	done
}
PACKAGES = "${PN} ${PN}-service ${PN}-steamvr ${PN}-dev"
ALLOW_EMPTY:${PN} = "1"
FILES:${PN}-dev = "${includedir}/oqvr-monado"
FILES:${PN}-service = "${OQVR_SVC_DIR}"
# It runs through the WiVRn bundle's loader, libraries and Turnip (oqvr-wv-run).
RDEPENDS:${PN}-service = "oqvr-wivrn oqvr-base-api-1"
RDEPENDS:${PN}-service:append = "${@' oqvr-ht-models' if d.getVar('OQVR_MONADO_HT') == '1' else ''}"
FILES:${PN}-steamvr = "${OQVR_STEAMVR_DIR}"
# Only without PACKAGECONFIG steamvr is it empty, and then not created: a set asking for it fails at once. A client of the
# service's own protocol, which has no version of its own: the two are always of one build.
RDEPENDS:${PN}-steamvr = "${PN}-service (= ${EXTENDPKGV})"
# The runtime is loaded by its manifest's path, never linked against: an unversioned .so in a runtime package is right.
INSANE_SKIP:${PN}-service = "dev-so"
# PACKAGES is fixed above (no -dbg); the programs are still stripped.
INHIBIT_PACKAGE_DEBUG_SPLIT = "1"

OQVR_DEPLOY_FILES = "monado.tar.xz"
# The series are this project's own, kept as git format-patch files; they carry no Upstream-Status tag.
ERROR_QA:remove = "patch-status"
WARN_QA:remove = "patch-status"

# One heavy C++ compile at a time (oqvr.conf OQVR_HEAVY_CXX_LOCK).
do_compile[lockfiles] += "${OQVR_HEAVY_CXX_LOCK}"
