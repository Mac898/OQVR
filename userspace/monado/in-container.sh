#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs inside the pinned x86_64 Debian container started by build.sh: Monado and oqvr-xrtest cross-built for
# aarch64, the bundle tree and a reproducible tarball.
# Mounts: /monado (Monado git checkout, read-only), /recipe (this directory, read-only), /turnip (the Turnip
# bundle, read-only), /dl (the Ceres tarball, read-only), /out (output). Environment: MONADO_COMMIT, IMAGE_REF
# (recorded only), BUILD_JOBS, DEBIAN_SNAPSHOT, RUNTIME (/runtime: a prebuilt runtime, mounted read-only, to bundle
# instead of building one).
set -eu
export DEBIAN_FRONTEND=noninteractive LC_ALL=C TZ=UTC
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1700000000}
export PYTHONHASHSEED=0
JOBS=${BUILD_JOBS:-$(nproc)}
R=/recipe
O=/out
BUNDLE=monado
TRIPLE=aarch64-linux-gnu
CERES_VERSION=2.2.0
CERES_SHA256=12efacfadbfdc1bbfa203c236e96f4d3c210bed96994288b3ff0c8e7c6f350d4
# Debian as it stood when the pinned image was made (snapshot.debian.org), the same as the Turnip build, so the
# packages built against match the glibc the Turnip bundle carries. YYYYMMDDTHHMMSSZ picks another time; "live"
# uses the image's own mirrors.
DEBIAN_SNAPSHOT=${DEBIAN_SNAPSHOT:-20261027T000000Z}

packages() {
	# Packages are cached under /out/apt (or APT_CACHE, shared between builds) so reruns are quick.
	mkdir -p ${APT_CACHE:-$O/apt}/archives/partial
	echo "Dir::Cache::archives \"${APT_CACHE:-$O/apt}/archives\";" > /etc/apt/apt.conf.d/90cache
	echo 'Binary::apt::APT::Keep-Downloaded-Packages "true";' > /etc/apt/apt.conf.d/91keep
	rm -f /etc/apt/apt.conf.d/docker-clean
	if [ "$DEBIAN_SNAPSHOT" != live ]; then
		case $DEBIAN_SNAPSHOT in
		[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]T[0-9][0-9][0-9][0-9][0-9][0-9]Z) ;;
		*) echo "error: DEBIAN_SNAPSHOT=$DEBIAN_SNAPSHOT is not YYYYMMDDTHHMMSSZ or live" >&2; exit 1 ;;
		esac
		src=/etc/apt/sources.list.d/debian.sources
		sed -i -e "s|^URIs: http://deb.debian.org/debian\$|URIs: http://snapshot.debian.org/archive/debian/$DEBIAN_SNAPSHOT/|" \
			-e "s|^URIs: http://deb.debian.org/debian-security\$|URIs: http://snapshot.debian.org/archive/debian-security/$DEBIAN_SNAPSHOT/|" \
			$src
		! grep -q '^URIs: http://deb.debian.org' $src || { echo "error: $src not moved to the snapshot" >&2; exit 1; }
		# A snapshot's Release files are past their Valid-Until by design.
		echo 'Acquire::Check-Valid-Until "false";' > /etc/apt/apt.conf.d/92snapshot
	fi
	dpkg --add-architecture arm64
	apt-get -qq update
	apt-get -qq install -y --no-install-recommends \
		cmake ninja-build pkgconf python3 glslang-tools git ca-certificates file xz-utils libeigen3-dev \
		build-essential gcc-$TRIPLE g++-$TRIPLE binutils-$TRIPLE libc6-dev:arm64 linux-libc-dev:arm64 \
		libvulkan-dev:arm64 libvulkan1:arm64 libudev-dev:arm64 libstdc++6:arm64 libgcc-s1:arm64 >/dev/null
}

# A clean tree of exactly MONADO_COMMIT plus the series, so local edits in the checkout never reach the build.
export_monado() {
	git config --global --add safe.directory /monado
	git -C /monado cat-file -e "$MONADO_COMMIT^{commit}" || { echo "error: $MONADO_COMMIT not in /monado" >&2; exit 1; }
	stamp="$MONADO_COMMIT $(cd $R/patches && cat series | xargs cat | sha256sum | cut -d' ' -f1)"
	if [ ! -f $O/monado-src/.stamp ] || [ "$(cat $O/monado-src/.stamp)" != "$stamp" ]; then
		rm -rf $O/monado-src $O/build-aarch64
		mkdir -p $O/monado-src
		git -C /monado archive --format=tar "$MONADO_COMMIT" | tar -x -C $O/monado-src
		for p in $(cat $R/patches/series); do
			(cd $O/monado-src && git apply $R/patches/$p) || { echo "error: $p does not apply" >&2; exit 1; }
		done
		echo "$stamp" > $O/monado-src/.stamp
	fi
	echo "monado: $MONADO_COMMIT + $(wc -l < $R/patches/series) patches"
}

toolchain() {
	cat > $O/aarch64.cmake <<EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER $TRIPLE-gcc)
set(CMAKE_CXX_COMPILER $TRIPLE-g++)
set(CMAKE_LIBRARY_ARCHITECTURE $TRIPLE)
set(CMAKE_FIND_ROOT_PATH /usr/$TRIPLE /usr)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
set(ENV{PKG_CONFIG_LIBDIR} /usr/lib/$TRIPLE/pkgconfig:/usr/share/pkgconfig)
EOF
}

# Ceres Solver for the constellation tracker (the controllers' LED tracking), static and position-independent so
# it links into libopenxr_monado.so and the bundle gains no library: miniglog, no gflags, SuiteSparse, LAPACK or
# CUDA; Eigen's sparse Cholesky is the one sparse solver the tracker asks for.
ceres_build() {
	cpre=$O/ceres-aarch64
	if [ -f $cpre/.ceres ] && [ "$(cat $cpre/.ceres)" = "$CERES_VERSION $CERES_SHA256" ]; then
		return 0
	fi
	tgz=/dl/ceres-solver-$CERES_VERSION.tar.gz
	echo "$CERES_SHA256  $tgz" | sha256sum -c - >/dev/null || { echo "error: $tgz is not $CERES_SHA256" >&2; exit 1; }
	rm -rf $cpre $cpre-src $cpre-build
	mkdir -p $cpre-src
	tar -xzf $tgz -C $cpre-src --strip-components=1
	cmake -S $cpre-src -B $cpre-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$O/aarch64.cmake \
		-DCMAKE_INSTALL_PREFIX=$cpre -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DBUILD_SHARED_LIBS=OFF \
		-DCMAKE_CXX_FLAGS="-ffile-prefix-map=$cpre-src=ceres -ffunction-sections -fdata-sections" \
		-DMINIGLOG=ON -DGFLAGS=OFF -DSUITESPARSE=OFF -DLAPACK=OFF -DUSE_CUDA=OFF -DEIGENSPARSE=ON -DEIGENMETIS=OFF \
		-DSCHUR_SPECIALIZATIONS=OFF -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF -DBUILD_BENCHMARKS=OFF \
		-DBUILD_DOCUMENTATION=OFF -DPROVIDE_UNINSTALL_TARGET=OFF -DEXPORT_BUILD_DIR=OFF \
		> $cpre-build.cmake.log 2>&1 || { tail -n 40 $cpre-build.cmake.log; exit 1; }
	ninja -C $cpre-build -j$JOBS install > $cpre-build.ninja.log 2>&1 \
		|| { grep -B2 -A12 -E "error|FAILED" $cpre-build.ninja.log | head -n 60; exit 1; }
	rm -rf $cpre-src $cpre-build
	echo "$CERES_VERSION $CERES_SHA256" > $cpre/.ceres
}

# Every driver off except quest2 (and simulated for a quick check); no service, no GUI, no GL, no X/Wayland.
DRIVERS_OFF="ANDROID ARDUINO BLUBUR_S1 CONTACTGLOVE DAYDREAM DEPTHAI EUROC HANDTRACKING TWRAP HDK HYDRA ILLIXR NS OHMD
OPENGLOVES PSMV PSSENSE PSVR PSVR2 QWERTY REALSENSE REMOTE RIFT RIFT_SENSOR RIFT_S ROKID STEAMVR_LIGHTHOUSE SURVIVE
ULV2 ULV5 VF VIVE WMR XREAL_AIR SIMULAVR SOLARXR UVC"

monado_build() {
	bdir=$O/build-aarch64
	opts=""
	for d in $DRIVERS_OFF; do opts="$opts -DXRT_BUILD_DRIVER_$d=OFF"; done
	cmake -S $O/monado-src -B $bdir -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$O/aarch64.cmake \
		-DCMAKE_C_FLAGS="-ffile-prefix-map=$O/monado-src=monado" \
		-DCMAKE_CXX_FLAGS="-ffile-prefix-map=$O/monado-src=monado" \
		-DBUILD_TESTING=OFF -DBUILD_DOC=OFF -DXRT_BUILD_SAMPLES=OFF \
		-DXRT_FEATURE_SERVICE=OFF -DXRT_FEATURE_OPENXR=ON -DXRT_MODULE_IPC=OFF \
		-DXRT_MODULE_MONADO_CLI=OFF -DXRT_MODULE_MONADO_GUI=OFF -DXRT_MODULE_AUX_HTC=OFF -DXRT_MODULE_AUX_VIVE=OFF \
		-DXRT_MODULE_OPENVR_STATE_TRACKER=OFF -DXRT_FEATURE_OPENVR=OFF -DXRT_FEATURE_STEAMVR_PLUGIN=OFF \
		-DXRT_FEATURE_TRACING=OFF -DXRT_FEATURE_COLOR_LOG=OFF -DXRT_FEATURE_DEBUG_GUI=OFF \
		-DXRT_FEATURE_WINDOW_PEEK=OFF -DXRT_HAVE_SYSTEM_CJSON=OFF \
		-DXRT_HAVE_LIBUDEV=OFF -DXRT_HAVE_OPENGL=OFF -DXRT_HAVE_OPENGL_GLX=OFF -DXRT_HAVE_OPENGLES=OFF \
		-DXRT_HAVE_EGL=OFF -DXRT_HAVE_SDL2=OFF -DXRT_HAVE_XCB=OFF -DXRT_HAVE_XLIB=OFF -DXRT_HAVE_XRANDR=OFF \
		-DXRT_HAVE_WAYLAND=OFF -DXRT_HAVE_WAYLAND_DIRECT=OFF -DXRT_HAVE_DBUS=OFF -DXRT_HAVE_SYSTEMD=OFF \
		-DXRT_HAVE_LIBBSD=OFF -DXRT_HAVE_OPENCV=OFF -DXRT_HAVE_LIBUSB=OFF -DXRT_HAVE_HIDAPI=OFF \
		-DXRT_HAVE_GST=OFF -DXRT_HAVE_JPEG=OFF -DXRT_HAVE_BIGCERES=ON -DCeres_DIR=$O/ceres-aarch64/lib/cmake/Ceres \
		-DXRT_HAVE_TRACY=OFF \
		-DXRT_HAVE_PERCETTO=OFF -DXRT_HAVE_ONNXRUNTIME=OFF -DXRT_HAVE_BLUETOOTH=OFF -DXRT_HAVE_LIBUVC=OFF \
		-DXRT_HAVE_REALSENSE=OFF -DXRT_HAVE_OPENVR=OFF \
		-DXRT_BUILD_DRIVER_SIMULATED=ON -DXRT_BUILD_DRIVER_QUEST2=ON $opts > $bdir.cmake.log 2>&1 \
		|| { tail -n 40 $bdir.cmake.log; exit 1; }
	grep -q "MODULE_CONSTELLATION_TRACKING: ON" $bdir.cmake.log || { echo "error: no constellation tracker" >&2; exit 1; }
	ninja -C $bdir -j$JOBS > $bdir.ninja.log 2>&1 \
		|| { grep -B2 -A12 -E "error|FAILED" $bdir.ninja.log | head -n 80; exit 1; }
}

# The shaders go into oqvr-xrtest as a generated SPIR-V header.
xrtest_build() {
	mkdir -p $O/gen
	glslangValidator -V --target-env vulkan1.0 --vn sky_vert_spv -o $O/gen/v.h $R/xrtest/shaders/sky.vert >/dev/null
	glslangValidator -V --target-env vulkan1.0 --vn sky_frag_spv -o $O/gen/f.h $R/xrtest/shaders/sky.frag >/dev/null
	{ echo "/* generated from shaders/sky.{vert,frag} by in-container.sh; do not edit */"; echo "#pragma once"
	  cat $O/gen/v.h $O/gen/f.h; } > $O/gen/shaders_xr.h
	$TRIPLE-gcc -std=gnu11 -O2 -g0 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers \
		-ffile-prefix-map=$R/xrtest=xrtest -I$O/gen -I$O/monado-src/src/external/openxr_includes \
		-o $O/oqvr-xrtest $R/xrtest/oqvr-xrtest.c -ldl -lm
}

needed() {
	$TRIPLE-readelf -d "$1" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'
}

bundle() {
	B=$O/bundle/$BUNDLE
	rm -rf $O/bundle
	# share/monado: Monado's config directory (XDG_CONFIG_HOME=<bundle>/share), empty. Monado creates it when it
	# finds no config file; shipping it means a run writes nothing into the bundle.
	mkdir -p $B/bin $B/lib $B/share/monado
	cp $O/oqvr-xrtest $B/bin/oqvr-xrtest
	$TRIPLE-strip --strip-all $B/bin/oqvr-xrtest
	cp $R/xrtest/oqvr-xrtest-run $B/bin/oqvr-xrtest-run
	# The quest2 driver's camera start and stop (OQVR_CAM_CTL), over oqvr-cam.
	cp $R/oqvr-cam-ctl $B/bin/oqvr-cam-ctl
	if [ -n "${RUNTIME:-}" ]; then
		cp $RUNTIME/libopenxr_monado.so $B/lib/   # stripped by ../slam
	else
		cp $O/build-aarch64/src/xrt/targets/openxr/libopenxr_monado.so $B/lib/
		$TRIPLE-strip --strip-unneeded $B/lib/libopenxr_monado.so
	fi
	# glibc, libdrm, zlib and Turnip exactly as in the Turnip bundle.
	for f in lib/ld-linux-aarch64.so.1 lib/libc.so.6 lib/libm.so.6 lib/libdrm.so.2 lib/libz.so.1 \
		lib/libvulkan_freedreno.so share/turnip_icd.json; do
		want=$(grep " turnip/$f\$" /turnip/SHA256SUMS | cut -d' ' -f1)
		got=$(sha256sum /turnip/$f | cut -d' ' -f1)
		[ -n "$want" ] && [ "$want" = "$got" ] || { echo "error: turnip/$f does not match its SHA256SUMS" >&2; exit 1; }
		cp /turnip/$f $B/$f
	done
	cp "$(readlink -f /usr/lib/$TRIPLE/libvulkan.so.1)" $B/lib/libvulkan.so.1
	cp "$(readlink -f /usr/lib/$TRIPLE/libstdc++.so.6)" $B/lib/libstdc++.so.6
	cp "$(readlink -f /usr/lib/$TRIPLE/libgcc_s.so.1)" $B/lib/libgcc_s.so.1
	# The OpenXR loader resolves a relative library_path against the manifest's directory.
	cat > $B/share/openxr_monado.json <<'EOF'
{
    "file_format_version": "1.0.0",
    "runtime": {
        "name": "Monado",
        "library_path": "../lib/libopenxr_monado.so"
    }
}
EOF
	chmod 755 $B/bin/* $B/lib/*.so*
	chmod 644 $B/share/*.json

	miss=0
	for f in $B/bin/oqvr-xrtest $B/lib/*.so*; do
		for n in $(needed "$f"); do
			[ -f $B/lib/$n ] || { echo "error: $f needs $n (not in the bundle)" >&2; miss=1; }
		done
	done
	[ $miss = 0 ]

	{
		echo "monado bundle: Monado (in-process OpenXR runtime, quest2 driver, q2kms target), oqvr-xrtest and Turnip," \
			"aarch64 glibc"
		echo "monado_commit $MONADO_COMMIT"
		echo "patches:"
		(cd $R/patches && cat series | xargs sha256sum | sed 's/^/  /')
		echo "image $IMAGE_REF"
		echo "debian snapshot $DEBIAN_SNAPSHOT"
		echo "ceres $CERES_VERSION $CERES_SHA256"
		[ -z "${RUNTIME:-}" ] || sed -n 's/^XRT_FEATURE_SLAM/runtime from ..\/slam: XRT_FEATURE_SLAM/p' $RUNTIME/BUILD-INFO.txt
		sed -n 's/^mesa_commit /turnip mesa_commit /p' /turnip/BUILD-INFO.txt
		echo "packages:"
		dpkg-query -W -f '  ${Package}:${Architecture} ${Version}\n' gcc-$TRIPLE g++-$TRIPLE libvulkan1:arm64 \
			libstdc++6:arm64 libgcc-s1:arm64 libeigen3-dev glslang-tools cmake ninja-build | sort
		echo "files:"
		(cd $B && find bin lib share -type f | sort | xargs sha256sum | sed 's/^/  /')
	} > $B/BUILD-INFO.txt
	# Checked from the bundle's parent directory before use: sha256sum -c monado/SHA256SUMS.
	(cd $O/bundle && find $BUNDLE/bin $BUNDLE/lib $BUNDLE/share $BUNDLE/BUILD-INFO.txt -type f | sort \
		| xargs sha256sum) > $B/SHA256SUMS
	# Sorted names, fixed mtime and owner; xz with CRC32, which BusyBox unxz reads.
	find $O/bundle -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
	tar --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner \
		-C $O/bundle -cf - $BUNDLE | xz -6 --check=crc32 -T1 > $O/$BUNDLE.tar.xz
	cd $O
	sha256sum $BUNDLE.tar.xz bundle/$BUNDLE/SHA256SUMS bundle/$BUNDLE/lib/libopenxr_monado.so \
		bundle/$BUNDLE/bin/oqvr-xrtest
}

# A prebuilt runtime must come from the same Monado commit and series.
check_runtime() {
	grep -qx "monado_commit $MONADO_COMMIT" $RUNTIME/BUILD-INFO.txt \
		|| { echo "error: $RUNTIME is not a build of $MONADO_COMMIT" >&2; exit 1; }
	sed -n '/^patches:$/,/^[^ ]/s/^  //p' $RUNTIME/BUILD-INFO.txt > $O/runtime-patches.txt
	(cd $R/patches && cat series | xargs sha256sum) | cmp -s - $O/runtime-patches.txt \
		|| { echo "error: $RUNTIME was built with another patch series" >&2; exit 1; }
	echo "runtime: $(sha256sum $RUNTIME/libopenxr_monado.so | cut -d' ' -f1) from $RUNTIME"
}

packages
export_monado
toolchain
if [ -n "${RUNTIME:-}" ]; then
	check_runtime
else
	ceres_build
	monado_build
fi
xrtest_build
bundle
