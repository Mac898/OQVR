#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs inside the pinned x86_64 Debian container started by build.sh: OpenCV (static, minimal module set), Basalt's
# VIT library and the SLAM-enabled Monado runtime, cross-built for aarch64; the add-on bundle and a reproducible
# tarball.
# Mounts: /basalt (Basalt checkout with the submodules, read-only), /monado (Monado git checkout, read-only), /recipe
# (this directory, read-only), /patches (../monado/patches, read-only), /dl (the OpenCV and Ceres tarballs,
# read-only), /out (output). Environment: BASALT_COMMIT, BASALT_SUBS, MONADO_COMMIT, IMAGE_REF (recorded only),
# BUILD_JOBS, DEBIAN_SNAPSHOT, VITCHECK.
set -eu
export DEBIAN_FRONTEND=noninteractive LC_ALL=C TZ=UTC
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1700000000}
export PYTHONHASHSEED=0
JOBS=${BUILD_JOBS:-$(nproc)}
R=/recipe
O=/out
TRIPLE=aarch64-linux-gnu
PA=$O/prefix-aarch64
OPENCV_TGZ=/dl/opencv-4.10.0.tar.gz
OPENCV_SHA=b2171af5be6b26f7a06b1229948bbb2bdaa74fcf5cd097e0af6378fce50a6eb9
CERES_VERSION=2.2.0
CERES_SHA256=12efacfadbfdc1bbfa203c236e96f4d3c210bed96994288b3ff0c8e7c6f350d4
# Kryo 585 = Cortex-A77 + Cortex-A55, both ARMv8.2-A with dotprod; tuned for the big cores.
AARCH64_ARCH="armv8.2-a+dotprod+fp16"
# The same Debian snapshot as ../turnip and ../monado, so the libraries match the glibc the bundles carry.
DEBIAN_SNAPSHOT=${DEBIAN_SNAPSHOT:-20261027T000000Z}

packages() {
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
		cmake ninja-build pkgconf python3 git ca-certificates file xz-utils libeigen3-dev glslang-tools \
		build-essential gcc-$TRIPLE g++-$TRIPLE binutils-$TRIPLE libc6-dev:arm64 linux-libc-dev:arm64 \
		libvulkan-dev:arm64 libvulkan1:arm64 libstdc++6:arm64 libgcc-s1:arm64 \
		libtbb-dev:arm64 libfmt-dev:arm64 libudev-dev:arm64 >/dev/null
	if [ "$VITCHECK" = 1 ]; then
		apt-get -qq install -y --no-install-recommends qemu-user >/dev/null
	fi
}

toolchain() {
	cat > $O/aarch64.cmake <<EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER $TRIPLE-gcc)
set(CMAKE_CXX_COMPILER $TRIPLE-g++)
set(CMAKE_LIBRARY_ARCHITECTURE $TRIPLE)
set(CMAKE_FIND_ROOT_PATH $PA /usr/$TRIPLE /usr)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
set(ENV{PKG_CONFIG_LIBDIR} /usr/lib/$TRIPLE/pkgconfig:/usr/share/pkgconfig)
EOF
}

# A clean tree of Basalt at BASALT_COMMIT and of each submodule in BASALT_SUBS at the commit Basalt's tree (or
# basalt-headers' tree, for its own submodules) records, so local edits in the checkout never reach the build.
export_basalt() {
	git config --global --add safe.directory '*'
	git -C /basalt cat-file -e "$BASALT_COMMIT^{commit}" || { echo "error: $BASALT_COMMIT not in /basalt" >&2; exit 1; }
	stamp="$BASALT_COMMIT $(echo $BASALT_SUBS)"
	if [ -f $O/basalt-src/.stamp ] && [ "$(cat $O/basalt-src/.stamp)" = "$stamp" ]; then
		return 0
	fi
	rm -rf $O/basalt-src $O/build-basalt-aarch64
	mkdir -p $O/basalt-src
	git -C /basalt archive --format=tar "$BASALT_COMMIT" | tar -x -C $O/basalt-src
	bh=$(git -C /basalt ls-tree "$BASALT_COMMIT" thirdparty/basalt-headers | awk '{print $3}')
	: > $O/basalt-subs.txt
	for s in $BASALT_SUBS; do
		case $s in
		thirdparty/basalt-headers/*) c=$(git -C /basalt/thirdparty/basalt-headers ls-tree "$bh" \
			"${s#thirdparty/basalt-headers/}" | awk '{print $3}') ;;
		*) c=$(git -C /basalt ls-tree "$BASALT_COMMIT" "$s" | awk '{print $3}') ;;
		esac
		git -C /basalt/$s cat-file -e "$c^{commit}" || { echo "error: $s: $c not in /basalt/$s" >&2; exit 1; }
		rm -rf $O/basalt-src/$s
		mkdir -p $O/basalt-src/$s
		git -C /basalt/$s archive --format=tar "$c" | tar -x -C $O/basalt-src/$s
		echo "$s $c" >> $O/basalt-subs.txt
	done
	echo "$stamp" > $O/basalt-src/.stamp
}

# Monado at MONADO_COMMIT with ../monado's series, exactly as ../monado builds it.
export_monado() {
	git -C /monado cat-file -e "$MONADO_COMMIT^{commit}" || { echo "error: $MONADO_COMMIT not in /monado" >&2; exit 1; }
	stamp="$MONADO_COMMIT $(cd /patches && cat series | xargs cat | sha256sum | cut -d' ' -f1)"
	if [ ! -f $O/monado-src/.stamp ] || [ "$(cat $O/monado-src/.stamp)" != "$stamp" ]; then
		rm -rf $O/monado-src $O/build-monado-aarch64
		mkdir -p $O/monado-src
		git -C /monado archive --format=tar "$MONADO_COMMIT" | tar -x -C $O/monado-src
		for p in $(cat /patches/series); do
			(cd $O/monado-src && git apply /patches/$p) || { echo "error: $p does not apply" >&2; exit 1; }
		done
		echo "$stamp" > $O/monado-src/.stamp
	fi
	echo "monado: $MONADO_COMMIT + $(wc -l < /patches/series) patches"
}

OPENCV_OPTS="-DBUILD_LIST=core,imgproc,imgcodecs,highgui,video,calib3d,features2d,flann
	-DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_opencv_apps=OFF
	-DBUILD_JAVA=OFF -DBUILD_opencv_python3=OFF -DBUILD_opencv_python2=OFF -DBUILD_DOCS=OFF
	-DWITH_GTK=OFF -DWITH_QT=OFF -DWITH_OPENGL=OFF -DWITH_FFMPEG=OFF -DWITH_GSTREAMER=OFF -DWITH_V4L=OFF
	-DWITH_1394=OFF -DWITH_TBB=OFF -DWITH_OPENMP=OFF -DWITH_IPP=OFF -DWITH_ITT=OFF -DWITH_OPENCL=OFF -DWITH_EIGEN=OFF
	-DWITH_LAPACK=OFF -DWITH_PROTOBUF=OFF -DWITH_JPEG=OFF -DWITH_TIFF=OFF -DWITH_WEBP=OFF -DWITH_OPENJPEG=OFF
	-DWITH_JASPER=OFF -DWITH_OPENEXR=OFF -DWITH_AVIF=OFF -DWITH_IMGCODEC_HDR=OFF -DWITH_IMGCODEC_SUNRASTER=OFF
	-DWITH_IMGCODEC_PFM=OFF -DWITH_PNG=ON -DBUILD_PNG=ON -DBUILD_ZLIB=ON -DWITH_ADE=OFF -DWITH_VA=OFF
	-DWITH_VA_INTEL=OFF -DWITH_WAYLAND=OFF -DWITH_GTK_2_X=OFF -DWITH_FREETYPE=OFF -DWITH_OBSENSOR=OFF
	-DWITH_CAROTENE=OFF -DWITH_KLEIDICV=OFF -DCV_TRACE=OFF -DOPENCV_GENERATE_PKGCONFIG=OFF
	-DCMAKE_POSITION_INDEPENDENT_CODE=ON -DENABLE_PIC=ON -DOPENCV_ENABLE_NONFREE=OFF"

# OpenCV for Basalt and Monado's SLAM tracker: static, only the modules they use, no third-party codecs but PNG.
opencv_build() {
	echo "$OPENCV_SHA  $OPENCV_TGZ" | sha256sum -c - >/dev/null || { echo "error: $OPENCV_TGZ is not $OPENCV_SHA" >&2; exit 1; }
	if [ -f $PA/.opencv ] && [ "$(cat $PA/.opencv)" = "$OPENCV_SHA" ]; then
		return 0
	fi
	rm -rf $O/opencv-src $O/build-opencv-aarch64 $PA
	mkdir -p $O/opencv-src
	tar -xzf $OPENCV_TGZ -C $O/opencv-src --strip-components=1
	# shellcheck disable=SC2086
	cmake -S $O/opencv-src -B $O/build-opencv-aarch64 -G Ninja -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_TOOLCHAIN_FILE=$O/aarch64.cmake -DCMAKE_INSTALL_PREFIX=$PA \
		-DCMAKE_C_FLAGS="-march=$AARCH64_ARCH -ffunction-sections -fdata-sections" \
		-DCMAKE_CXX_FLAGS="-march=$AARCH64_ARCH -ffunction-sections -fdata-sections" \
		$OPENCV_OPTS > $O/build-opencv-aarch64.cmake.log 2>&1 || { tail -n 40 $O/build-opencv-aarch64.cmake.log; exit 1; }
	ninja -C $O/build-opencv-aarch64 -j$JOBS install > $O/build-opencv-aarch64.ninja.log 2>&1 \
		|| { grep -B2 -A12 -E "error|FAILED" $O/build-opencv-aarch64.ninja.log | head -n 60; exit 1; }
	rm -rf $O/opencv-src $O/build-opencv-aarch64
	echo "$OPENCV_SHA" > $PA/.opencv
}

# libbasalt.so only (the VIT interface Monado loads), float instantiations, no GUI, no tests.
basalt_build() {
	bdir=$O/build-basalt-aarch64
	cmake -S $O/basalt-src -B $bdir -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$O/aarch64.cmake \
		-DBASALT_BUILD_SHARED_LIBRARY_ONLY=ON -DBASALT_BUILD_VISUALIZATION=OFF -DBASALT_ENABLE_ROSBAG2=OFF \
		-DBASALT_INSTANTIATIONS_DOUBLE=OFF -DBASALT_INSTANTIATIONS_FLOAT=ON -DBASALT_BUILD_TESTS=OFF \
		-DSKIP_PERFORMANCE_COMPARISON=ON -DJUST_INSTALL_CEREAL=ON \
		-DCXX_MARCH="$AARCH64_ARCH" -DCMAKE_CXX_COMPILER_LAUNCHER= -DCMAKE_C_COMPILER_LAUNCHER= \
		-DCMAKE_CXX_FLAGS="-ffile-prefix-map=$O/basalt-src=basalt" \
		-DCMAKE_SHARED_LINKER_FLAGS="-Wl,--gc-sections" \
		-DOpenCV_DIR=$PA/lib/cmake/opencv4 > $bdir.cmake.log 2>&1 || { tail -n 40 $bdir.cmake.log; exit 1; }
	ninja -C $bdir -j$JOBS basalt > $bdir.ninja.log 2>&1 \
		|| { grep -B2 -A12 -E "error|FAILED" $bdir.ninja.log | head -n 80; exit 1; }
}

# Ceres Solver for the constellation tracker, as in ../monado: static and position-independent.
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

# ../monado's configuration plus OpenCV and XRT_FEATURE_SLAM (the VIT loader), with unused sections dropped.
DRIVERS_OFF="ANDROID ARDUINO BLUBUR_S1 CONTACTGLOVE DAYDREAM DEPTHAI EUROC HANDTRACKING TWRAP HDK HYDRA ILLIXR NS OHMD
OPENGLOVES PSMV PSSENSE PSVR PSVR2 QWERTY REALSENSE REMOTE RIFT RIFT_SENSOR RIFT_S ROKID STEAMVR_LIGHTHOUSE SURVIVE
ULV2 ULV5 VF VIVE WMR XREAL_AIR SIMULAVR SOLARXR UVC V4L2"

monado_build() {
	bdir=$O/build-monado-aarch64
	opts=""
	for d in $DRIVERS_OFF; do opts="$opts -DXRT_BUILD_DRIVER_$d=OFF"; done
	# shellcheck disable=SC2086
	cmake -S $O/monado-src -B $bdir -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$O/aarch64.cmake \
		-DCMAKE_C_FLAGS="-ffile-prefix-map=$O/monado-src=monado" \
		-DCMAKE_CXX_FLAGS="-ffile-prefix-map=$O/monado-src=monado" \
		-DCMAKE_SHARED_LINKER_FLAGS="-Wl,--gc-sections" -DCMAKE_EXE_LINKER_FLAGS="-Wl,--gc-sections" \
		-DBUILD_TESTING=OFF -DBUILD_DOC=OFF -DXRT_BUILD_SAMPLES=OFF \
		-DXRT_FEATURE_SERVICE=OFF -DXRT_FEATURE_OPENXR=ON -DXRT_MODULE_IPC=OFF \
		-DXRT_MODULE_MONADO_CLI=OFF -DXRT_MODULE_MONADO_GUI=OFF -DXRT_MODULE_AUX_HTC=OFF -DXRT_MODULE_AUX_VIVE=OFF \
		-DXRT_MODULE_OPENVR_STATE_TRACKER=OFF -DXRT_FEATURE_OPENVR=OFF -DXRT_FEATURE_STEAMVR_PLUGIN=OFF \
		-DXRT_FEATURE_TRACING=OFF -DXRT_FEATURE_COLOR_LOG=OFF -DXRT_FEATURE_DEBUG_GUI=OFF \
		-DXRT_FEATURE_WINDOW_PEEK=OFF -DXRT_HAVE_SYSTEM_CJSON=OFF \
		-DXRT_HAVE_LIBUDEV=OFF -DXRT_HAVE_OPENGL=OFF -DXRT_HAVE_OPENGL_GLX=OFF -DXRT_HAVE_OPENGLES=OFF \
		-DXRT_HAVE_EGL=OFF -DXRT_HAVE_SDL2=OFF -DXRT_HAVE_XCB=OFF -DXRT_HAVE_XLIB=OFF -DXRT_HAVE_XRANDR=OFF \
		-DXRT_HAVE_WAYLAND=OFF -DXRT_HAVE_WAYLAND_DIRECT=OFF -DXRT_HAVE_DBUS=OFF -DXRT_HAVE_SYSTEMD=OFF \
		-DXRT_HAVE_LIBBSD=OFF -DXRT_HAVE_LIBUSB=OFF -DXRT_HAVE_HIDAPI=OFF \
		-DXRT_HAVE_GST=OFF -DXRT_HAVE_JPEG=OFF -DXRT_HAVE_BIGCERES=ON -DCeres_DIR=$O/ceres-aarch64/lib/cmake/Ceres \
		-DXRT_HAVE_TRACY=OFF \
		-DXRT_HAVE_PERCETTO=OFF -DXRT_HAVE_ONNXRUNTIME=OFF -DXRT_HAVE_BLUETOOTH=OFF -DXRT_HAVE_LIBUVC=OFF \
		-DXRT_HAVE_REALSENSE=OFF -DXRT_HAVE_OPENVR=OFF -DXRT_HAVE_OPENCV=ON -DXRT_FEATURE_SLAM=ON \
		-DOpenCV_DIR=$PA/lib/cmake/opencv4 \
		-DXRT_BUILD_DRIVER_SIMULATED=ON -DXRT_BUILD_DRIVER_QUEST2=ON $opts > $bdir.cmake.log 2>&1 \
		|| { tail -n 40 $bdir.cmake.log; exit 1; }
	grep -qE "MODULE_CONSTELLATION_TRACKING: +ON" $bdir.cmake.log || { echo "error: no constellation tracker" >&2; exit 1; }
	grep -qE "FEATURE_SLAM: +ON" $bdir.cmake.log || { echo "error: no SLAM feature" >&2; exit 1; }
	ninja -C $bdir -j$JOBS > $bdir.ninja.log 2>&1 \
		|| { grep -B2 -A12 -E "error|FAILED" $bdir.ninja.log | head -n 80; exit 1; }
}

needed() {
	$TRIPLE-readelf -d "$1" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'
}

# Libraries the Monado bundle already carries (glibc, libstdc++, libgcc_s, Vulkan loader, libdrm, zlib).
IN_MONADO="ld-linux-aarch64.so.1 libc.so.6 libm.so.6 libstdc++.so.6 libgcc_s.so.1 libvulkan.so.1 libdrm.so.2 libz.so.1"
in_monado() {
	for m in $IN_MONADO; do [ "$1" = "$m" ] && return 0; done
	return 1
}

bundle() {
	# The runtime: for the Monado bundle (RUNTIME=OUT/runtime ../monado/build.sh); it needs nothing beyond it.
	rm -rf $O/runtime
	mkdir -p $O/runtime
	cp $O/build-monado-aarch64/src/xrt/targets/openxr/libopenxr_monado.so $O/runtime/libopenxr_monado.so
	$TRIPLE-strip --strip-unneeded $O/runtime/libopenxr_monado.so
	for n in $(needed $O/runtime/libopenxr_monado.so); do
		in_monado $n || { echo "error: the runtime needs $n (not in the Monado bundle)" >&2; exit 1; }
	done
	{
		echo "monado_commit $MONADO_COMMIT"
		echo "patches:"
		(cd /patches && cat series | xargs sha256sum | sed 's/^/  /')
		echo "XRT_FEATURE_SLAM=ON, OpenCV 4.10.0 static ($OPENCV_SHA)"
	} > $O/runtime/BUILD-INFO.txt

	B=$O/bundle/slam
	rm -rf $O/bundle
	mkdir -p $B/lib $B/share
	cp $O/build-basalt-aarch64/libbasalt.so.2.0.1 $B/lib/libbasalt.so
	$TRIPLE-strip --strip-unneeded $B/lib/libbasalt.so
	# Basalt's runtime libraries beyond the Monado bundle (TBB and fmt) and theirs, from Debian arm64.
	for pass in 1 2; do
		for f in $B/lib/*.so*; do
			for n in $(needed "$f"); do
				in_monado $n || [ -f $B/lib/$n ] || cp "$(readlink -f /usr/lib/$TRIPLE/$n)" $B/lib/$n
			done
		done
	done
	for f in $B/lib/*.so*; do
		for n in $(needed "$f"); do
			in_monado $n || [ -f $B/lib/$n ] || { echo "error: $f needs $n (not in the bundle)" >&2; exit 1; }
		done
	done
	chmod 755 $B/lib/*.so*
	cp $R/basalt-q2.toml.in $B/share/basalt-q2.toml.in
	# Basalt's VIO settings for Monado's tracking, unchanged (the driver embeds the same file).
	cp $O/basalt-src/data/msd/msdmo_config.json $B/share/basalt-q2-config.json
	chmod 644 $B/share/*
	{
		echo "oqvr-slam add-on: libbasalt.so (VIT) and its libraries; the runtime is the Monado bundle's"
		echo "lib/libopenxr_monado.so (the SLAM-enabled build, $(sha256sum $O/runtime/libopenxr_monado.so | cut -d' ' -f1))"
		echo "monado_commit $MONADO_COMMIT + ../monado/patches"
		echo "basalt_commit $BASALT_COMMIT"
		sed 's/^/basalt_sub /' $O/basalt-subs.txt
		echo "opencv 4.10.0 static ($OPENCV_SHA) modules core,imgproc,imgcodecs,highgui,video,calib3d,features2d,flann"
		echo "image $IMAGE_REF"
		echo "debian snapshot $DEBIAN_SNAPSHOT"
		echo "packages:"
		dpkg-query -W -f '  ${Package}:${Architecture} ${Version}\n' gcc-$TRIPLE g++-$TRIPLE libtbb-dev:arm64 \
			libfmt-dev:arm64 cmake ninja-build | sort
		echo "files:"
		(cd $B && find lib share -type f | sort | xargs sha256sum | sed 's/^/  /')
	} > $B/BUILD-INFO.txt
	# Checked from the bundle's parent directory before use: sha256sum -c slam/SHA256SUMS. Written outside the
	# tree first, so the list does not name itself.
	(cd $O/bundle && find slam -type f | sort | xargs sha256sum) > $O/SHA256SUMS.slam
	mv $O/SHA256SUMS.slam $B/SHA256SUMS
	# Sorted names, fixed mtime and owner; xz with CRC32, which BusyBox unxz reads.
	find $O/bundle -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
	tar --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner \
		-C $O/bundle -cf - slam | xz -6 --check=crc32 -T1 > $O/oqvr-slam.tar.xz
	cd $O
	sha256sum oqvr-slam.tar.xz bundle/slam/SHA256SUMS bundle/slam/lib/* runtime/libopenxr_monado.so
}

# The bundle's libbasalt.so through VIT under qemu-user, on Debian's arm64 glibc and libstdc++.
vitcheck() {
	mkdir -p $O/test
	$TRIPLE-gcc -std=gnu11 -O2 -Wall -Wextra -Werror -I$O/monado-src/src/external/vit_includes/vit \
		-o $O/test/vitcheck $R/vitcheck.c -ldl
	timeout 900 qemu-aarch64 /usr/lib/$TRIPLE/ld-linux-aarch64.so.1 --library-path $O/bundle/slam/lib:/usr/lib/$TRIPLE \
		$O/test/vitcheck $O/bundle/slam/lib/libbasalt.so
}

packages
toolchain
export_basalt
export_monado
opencv_build
basalt_build
ceres_build
monado_build
bundle
if [ "$VITCHECK" = 1 ]; then vitcheck; fi
