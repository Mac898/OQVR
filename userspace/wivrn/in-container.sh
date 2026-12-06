#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs inside the pinned x86_64 Debian container started by build.sh: the WiVRn client cross-built for aarch64
# (V4L2 decoder for venus/iris, FFmpeg software fallback), the wv bundle tree and a reproducible tarball.
# Mounts: /wivrn (WiVRn git checkout, read-only), /recipe (this directory, read-only), /monado (the Monado bundle,
# read-only), /dl (the FFmpeg and KTX-Software tarballs, read-only), /out (output).
# Environment: WIVRN_COMMIT, WIVRN_DESC, WIVRN_PATCHED (1: WIVRN_COMMIT already has the series), IMAGE_REF (recorded
# only), BUILD_JOBS, DEBIAN_SNAPSHOT.
set -eu
export DEBIAN_FRONTEND=noninteractive LC_ALL=C TZ=UTC
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1700000000}
export PYTHONHASHSEED=0
JOBS=${BUILD_JOBS:-$(nproc)}
R=/recipe
O=/out
BUNDLE=wv
TRIPLE=aarch64-linux-gnu
FFMPEG_VER=7.1.2
FFMPEG_SHA256=089bc60fb59d6aecc5d994ff530fd0dcb3ee39aa55867849a2bbc4e555f9c304
# The same KTX-Software release WiVRn pins for libktx (CMakeLists.txt KTX_VERSION, URL_HASH); here for the host
# `ktx` tool that encodes the client's textures at build time.
KTX_VER=4.4.2
KTX_SHA256=9412cb45045a503005acd47d98f9e8b47154634a50b4df21e17a1dfa8971d323
# Debian as it stood when the pinned image was made (snapshot.debian.org), so the arm64 glibc stays the one the
# Monado bundle carries. YYYYMMDDTHHMMSSZ picks another time; "live" uses the image's own mirrors.
DEBIAN_SNAPSHOT=${DEBIAN_SNAPSHOT:-20261027T000000Z}

# Host tools: build system, shader compiler and optimiser, hexdump (CompileGLSL), rsvg-convert and gettext
# (assets, translations), a native compiler for the ktx tool.
HOST="cmake ninja-build pkgconf python3 glslang-tools spirv-tools git ca-certificates file xz-utils bsdextrautils
librsvg2-bin gettext build-essential curl nasm"
# Client libraries for a target ($1 = arch suffix, e.g. :arm64 or empty). libx11-dev: the OpenXR SDK's configure
# insists on the headers of one presentation backend (its tests'); the loader itself links no X11 (checked in bundle).
libs() {
	for p in libvulkan-dev libvulkan1 \
		libssl-dev libfontconfig-dev libfreetype-dev libharfbuzz-dev libcurl4-openssl-dev linux-libc-dev \
		libx11-dev libasound2-dev \
		libstdc++6 libgcc-s1; do
		printf '%s%s ' $p "$1"
	done
}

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
	apt-get -qq install -y --no-install-recommends $HOST gcc-$TRIPLE g++-$TRIPLE binutils-$TRIPLE \
		libc6-dev:arm64 $(libs :arm64) fonts-dejavu-core >/dev/null
}

# A clean tree of exactly WIVRN_COMMIT plus the series, so local edits in the checkout never reach the build.
export_wivrn() {
	git config --global --add safe.directory /wivrn
	git -C /wivrn cat-file -e "$WIVRN_COMMIT^{commit}" || { echo "error: $WIVRN_COMMIT not in /wivrn" >&2; exit 1; }
	if [ "${WIVRN_PATCHED:-0}" = 1 ]; then
		stamp="$WIVRN_COMMIT patched"
	else
		stamp="$WIVRN_COMMIT $(cd $R/patches && cat series | xargs cat | sha256sum | cut -d' ' -f1)"
	fi
	if [ ! -f $O/wivrn-src/.stamp ] || [ "$(cat $O/wivrn-src/.stamp)" != "$stamp" ]; then
		rm -rf $O/wivrn-src $O/build-aarch64
		mkdir -p $O/wivrn-src
		git -C /wivrn archive --format=tar "$WIVRN_COMMIT" | tar -x -C $O/wivrn-src
		if [ "${WIVRN_PATCHED:-0}" != 1 ]; then
			for p in $(cat $R/patches/series); do
				(cd $O/wivrn-src && git apply $R/patches/$p) || { echo "error: $p does not apply" >&2; exit 1; }
			done
		fi
		echo "$stamp" > $O/wivrn-src/.stamp
	fi
	if [ "${WIVRN_PATCHED:-0}" = 1 ]; then
		echo "wivrn: $WIVRN_COMMIT ($WIVRN_DESC), the series already applied"
	else
		echo "wivrn: $WIVRN_COMMIT ($WIVRN_DESC) + $(wc -l < $R/patches/series) patches"
	fi
}

toolchain() {
	cat > $O/aarch64.cmake <<EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER $TRIPLE-gcc)
set(CMAKE_CXX_COMPILER $TRIPLE-g++)
set(CMAKE_LIBRARY_ARCHITECTURE $TRIPLE)
set(CMAKE_FIND_ROOT_PATH /usr/$TRIPLE /usr $O/ffmpeg-aarch64)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
set(ENV{PKG_CONFIG_LIBDIR} $O/ffmpeg-aarch64/lib/pkgconfig:/usr/lib/$TRIPLE/pkgconfig:/usr/share/pkgconfig)
EOF
}

# The host `ktx` tool (KTX-Software tools, x86), cached in $O/host-ktx.
host_ktx() {
	[ -x $O/host-ktx/bin/ktx ] && return 0
	f=/dl/KTX-Software-$KTX_VER.tar.gz
	echo "$KTX_SHA256  $f" | sha256sum -c --quiet
	rm -rf $O/ktx-src $O/ktx-build
	mkdir -p $O/ktx-src
	tar --no-same-owner -xzf $f -C $O/ktx-src --strip-components=1
	cmake -S $O/ktx-src -B $O/ktx-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKTX_FEATURE_TOOLS=ON \
		-DKTX_FEATURE_TESTS=OFF -DKTX_FEATURE_LOADTEST_APPS=OFF -DKTX_FEATURE_DOC=OFF -DKTX_FEATURE_GL_UPLOAD=OFF \
		-DKTX_FEATURE_VK_UPLOAD=OFF -DKTX_FEATURE_JNI=OFF -DKTX_FEATURE_PY=OFF -DBASISU_SUPPORT_OPENCL=OFF \
		-DCMAKE_INSTALL_PREFIX=$O/host-ktx > $O/ktx-build.cmake.log 2>&1 || { tail -n 30 $O/ktx-build.cmake.log; exit 1; }
	ninja -C $O/ktx-build -j$JOBS install > $O/ktx-build.ninja.log 2>&1 \
		|| { grep -B2 -A12 -E "error|FAILED" $O/ktx-build.ninja.log | head -n 60; exit 1; }
	$O/host-ktx/bin/ktx --version
}

# A minimal FFmpeg: libavcodec (H.264 and HEVC software decoders and parsers only), libavutil, libswscale; no
# external libraries, no programs. $1 = aarch64 | x86, $2 = prefix.
ffmpeg_build() {
	[ -f $2/lib/pkgconfig/libavcodec.pc ] && return 0
	f=/dl/ffmpeg-$FFMPEG_VER.tar.xz
	echo "$FFMPEG_SHA256  $f" | sha256sum -c --quiet
	src=$O/ffmpeg-src-$1
	rm -rf $src $2
	mkdir -p $src
	tar --no-same-owner -xJf $f -C $src --strip-components=1
	cross=""
	[ $1 = aarch64 ] && cross="--enable-cross-compile --arch=aarch64 --target-os=linux --cross-prefix=$TRIPLE-"
	(cd $src && ./configure --prefix=$2 $cross --disable-everything --disable-autodetect --disable-programs \
		--disable-doc --disable-avdevice --disable-avformat --disable-avfilter --disable-swresample \
		--disable-network --enable-shared --disable-static --enable-pic \
		--enable-decoder=h264,hevc --enable-parser=h264,hevc \
		--extra-cflags="-ffile-prefix-map=$src=ffmpeg" > $O/ffmpeg-$1.configure.log 2>&1) \
		|| { tail -n 30 $O/ffmpeg-$1.configure.log; exit 1; }
	make -C $src -j$JOBS install > $O/ffmpeg-$1.make.log 2>&1 || { tail -n 40 $O/ffmpeg-$1.make.log; exit 1; }
	ls $2/lib/*.so.*[0-9]
}

# WiVRn client: $1 build dir, $2 toolchain file or "", $3 ffmpeg prefix.
wivrn_build() {
	bdir=$1
	mkdir -p $O/fetch
	PKG_CONFIG_PATH=$3/lib/pkgconfig cmake -S $O/wivrn-src -B $bdir -G Ninja -DCMAKE_BUILD_TYPE=Release \
		${2:+-DCMAKE_TOOLCHAIN_FILE=$2} \
		-DCMAKE_C_FLAGS="-ffile-prefix-map=$O/wivrn-src=wivrn" -DCMAKE_CXX_FLAGS="-ffile-prefix-map=$O/wivrn-src=wivrn" \
		-DFETCHCONTENT_BASE_DIR=$O/fetch/$(basename $bdir) -DFETCHCONTENT_QUIET=ON \
		-DGIT_DESC="$WIVRN_DESC-quest2" -DGIT_COMMIT="$WIVRN_COMMIT" \
		-DKTX=$O/host-ktx/bin/ktx -DENABLE_COLOURED_OUTPUT=OFF \
		-DWIVRN_BUILD_CLIENT=ON -DWIVRN_BUILD_SERVER=OFF -DWIVRN_BUILD_SERVER_LIBRARY=OFF \
		-DWIVRN_BUILD_DASHBOARD=OFF -DWIVRN_BUILD_WIVRNCTL=OFF -DWIVRN_BUILD_DISSECTOR=OFF -DWIVRN_BUILD_TEST=OFF \
		-DWIVRN_USE_V4L2=ON -DWIVRN_FFMPEG_FALLBACK=ON -DWIVRN_USE_PIPEWIRE=OFF -DWIVRN_USE_ALSA=ON \
		-DWIVRN_USE_SYSTEM_OPENXR=OFF -DWIVRN_USE_SYSTEM_LIBKTX=OFF -DWIVRN_USE_SYSTEM_BOOST=OFF \
		-DWIVRN_USE_SYSTEM_FREETYPE=ON -DWIVRN_OPENXR_MANIFEST_TYPE=absolute \
		> $bdir.cmake.log 2>&1 || { tail -n 40 $bdir.cmake.log; exit 1; }
	grep -E "WiVRn|V4L2|ALSA|Client|client" $bdir.cmake.log | head -n 14 || true
	ninja -C $bdir -j$JOBS > $bdir.ninja.log 2>&1 \
		|| { grep -B2 -A16 -E "error|FAILED" $bdir.ninja.log | head -n 100; exit 1; }
	ls -l $bdir/bin/wivrn
}

# The decoder benchmark: $1 compiler, $2 FFmpeg prefix, $3 output.
decbench() {
	$1 -std=gnu11 -O2 -Wall -Wextra -Werror -ffile-prefix-map=$R=wivrn -I$2/include -o $3 $R/oqvr-wv-decbench.c \
		-L$2/lib -lavcodec -lswscale -lavutil -lpthread
}

needed() {
	$TRIPLE-readelf -d "$1" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'
}

# Files the bundle takes from the Monado bundle, byte for byte (glibc, libdrm, zlib, Turnip, the Vulkan loader,
# libstdc++, libgcc_s, Monado, and the driver's camera control program).
MONADO_FILES="lib/ld-linux-aarch64.so.1 lib/libc.so.6 lib/libm.so.6 lib/libdrm.so.2 lib/libz.so.1
lib/libvulkan_freedreno.so lib/libvulkan.so.1 lib/libstdc++.so.6 lib/libgcc_s.so.1 lib/libopenxr_monado.so
bin/oqvr-cam-ctl"

bundle() {
	B=$O/bundle/$BUNDLE
	rm -rf $O/bundle
	mkdir -p $B/bin $B/lib $B/share/fonts $B/share/wivrn
	cp $O/build-aarch64/bin/wivrn $B/bin/wivrn-client
	$TRIPLE-strip --strip-all $B/bin/wivrn-client
	decbench $TRIPLE-gcc $O/ffmpeg-aarch64 $B/bin/oqvr-wv-decbench
	$TRIPLE-strip --strip-all $B/bin/oqvr-wv-decbench
	cp -rL $O/build-aarch64/client/share/wivrn/assets $B/share/wivrn/assets
	cp -rL $O/build-aarch64/client/share/locale $B/share/locale
	cp "$(readlink -f $O/fetch/build-aarch64/openxr_loader-build/src/loader/libopenxr_loader.so.1)" \
		$B/lib/libopenxr_loader.so.1
	$TRIPLE-strip --strip-unneeded $B/lib/libopenxr_loader.so.1
	for f in libavcodec.so.61 libavutil.so.59 libswscale.so.8; do
		cp "$(readlink -f $O/ffmpeg-aarch64/lib/$f)" $B/lib/$f
		$TRIPLE-strip --strip-unneeded $B/lib/$f
	done

	# amixer (alsa-utils, as Debian ships it) for oqvr-wv-run's and oqvr-vol's mixer setup, and alsa-lib's
	# configuration: the headset's root filesystem has neither. oqvr-wv-run points ALSA_CONFIG_DIR at share/alsa.
	rm -rf $O/debs && mkdir -p $O/debs
	(cd $O/debs && apt-get -qq -o APT::Sandbox::User=root download alsa-utils:arm64)
	deb=$(ls $O/debs/alsa-utils_*_arm64.deb)
	dpkg-deb -x $deb $O/debs/x
	cp $O/debs/x/usr/bin/amixer $B/bin/amixer
	cp -r /usr/share/alsa $B/share/alsa
	rm -rf $B/share/alsa/ucm2 $B/share/alsa/topology $B/share/alsa/init

	# The Monado bundle's files, each checked against its SHA256SUMS (whose paths start with the bundle's name).
	mb=$(sed -n '1s|^[0-9a-f]*  \([^/]*\)/.*|\1|p' /monado/SHA256SUMS)
	for f in $MONADO_FILES; do
		want=$(grep " $mb/$f\$" /monado/SHA256SUMS | cut -d' ' -f1)
		got=$(sha256sum /monado/$f | cut -d' ' -f1)
		[ -n "$want" ] && [ "$want" = "$got" ] || { echo "error: $mb/$f does not match its SHA256SUMS" >&2; exit 1; }
		cp /monado/$f $B/$f
	done

	# The rest of the closure from Debian arm64 (fontconfig, freetype, harfbuzz, curl, OpenSSL ...).
	# glibc's other libraries (libmvec, libresolv ...) must be the same glibc build as the bundled libc.so.6.
	cmp -s /monado/lib/libc.so.6 "$(readlink -f /lib/$TRIPLE/libc.so.6)" \
		|| { echo "error: Debian's arm64 libc.so.6 differs from the Monado bundle's; glibc libraries would mix" >&2; exit 1; }
	added=1
	while [ $added = 1 ]; do
		added=0
		for f in $B/bin/wivrn-client $B/bin/amixer $B/lib/*.so*; do
			for n in $(needed "$f"); do
				[ -f $B/lib/$n ] && continue
				src=""
				for d in /usr/lib/$TRIPLE /lib/$TRIPLE; do
					[ -e $d/$n ] && { src=$(readlink -f $d/$n); break; }
				done
				[ -n "$src" ] || { echo "error: $f needs $n (not found)" >&2; exit 1; }
				cp "$src" $B/lib/$n
				added=1
			done
		done
	done
	chmod 755 $B/bin/* $B/lib/*.so*

	# Fonts: the client asks fontconfig for "Noto Sans"; DejaVu Sans is what it gets (any font serves).
	cp /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf $B/share/fonts/
	cp $R/fonts.conf $B/share/fonts.conf
	# The bundle runs from /tmp/oqvr/wv (the lobby links it there), so its manifests name absolute paths.
	cat > $B/share/turnip_icd.json <<'EOF'
{
    "file_format_version": "1.0.1",
    "ICD": {
        "library_path": "/tmp/oqvr/wv/lib/libvulkan_freedreno.so",
        "api_version": "1.4.363"
    }
}
EOF
	cat > $B/share/openxr_monado.json <<'EOF'
{
    "file_format_version": "1.0.0",
    "runtime": {
        "name": "Monado (in-process)",
        "library_path": "/tmp/oqvr/wv/lib/libopenxr_monado.so"
    }
}
EOF
	for f in oqvr-wv-run oqvr-vol; do
		cp $R/$f $B/bin/$f
		chmod 755 $B/bin/$f
	done
	find $B/share -type f -exec chmod 644 {} +
	find $B/share -type d -exec chmod 755 {} +

	if needed $B/lib/libopenxr_loader.so.1 | grep -q X11; then echo "error: the OpenXR loader links X11" >&2; exit 1; fi
	echo "needed:"; for f in $B/bin/wivrn-client $B/bin/amixer $B/lib/libavcodec.so.61 $B/lib/libopenxr_loader.so.1; do
		echo "  $(basename $f): $(needed $f | tr '\n' ' ')"; done
	echo "libraries: $(ls $B/lib | wc -l)"

	{
		echo "wv bundle: the WiVRn client (native Linux OpenXR app; V4L2 venus/iris decoder, FFmpeg software"
		echo "fallback) with Monado (in-process runtime) through the Khronos OpenXR loader; aarch64 glibc"
		echo "wivrn_commit $WIVRN_COMMIT ($WIVRN_DESC)"
		if [ "${WIVRN_PATCHED:-0}" = 1 ]; then
			echo "patches: in the commit"
		else
			echo "patches:"
			(cd $R/patches && cat series | xargs sha256sum | sed 's/^/  /')
		fi
		echo "image $IMAGE_REF"
		echo "monado bundle SHA256SUMS $(sha256sum /monado/SHA256SUMS | cut -d' ' -f1)"
		sed -n 's/^monado_commit /monado_commit /p; s/^turnip mesa_commit /turnip mesa_commit /p' /monado/BUILD-INFO.txt
		echo "ffmpeg $FFMPEG_VER ($FFMPEG_SHA256): h264, hevc decoders only; ktx tool $KTX_VER"
		echo "audio: ALSA backend; amixer from $(basename $deb) ($(sha256sum $deb | cut -d' ' -f1))"
		echo "debian snapshot $DEBIAN_SNAPSHOT"
		echo "packages:"
		dpkg-query -W -f '  ${Package}:${Architecture} ${Version}\n' gcc-$TRIPLE g++-$TRIPLE cmake glslang-tools \
			spirv-tools $(libs :arm64) libasound2t64:arm64 libasound2-data fonts-dejavu-core 2>/dev/null | sort
		echo "files:"
		(cd $B && find bin lib share -type f -print0 | sort -z | xargs -0 sha256sum | sed 's/^/  /')
		echo "run: see bin/oqvr-wv-run (from /tmp)"
	} > $B/BUILD-INFO.txt
	# Checked from the bundle's parent directory before use: sha256sum -c wv/SHA256SUMS.
	(cd $O/bundle && find $BUNDLE -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum) > $O/SHA256SUMS.tmp
	mv $O/SHA256SUMS.tmp $B/SHA256SUMS
	# Sorted names, fixed mtime and owner; xz with CRC32, which BusyBox unxz reads.
	find $O/bundle -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
	tar --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner \
		-C $O/bundle -cf - $BUNDLE | xz -6 --check=crc32 -T1 > $O/oqvr-$BUNDLE.tar.xz
	cd $O
	sha256sum oqvr-$BUNDLE.tar.xz bundle/$BUNDLE/SHA256SUMS bundle/$BUNDLE/bin/wivrn-client
}

packages
export_wivrn
toolchain
host_ktx
ffmpeg_build aarch64 $O/ffmpeg-aarch64
wivrn_build $O/build-aarch64 $O/aarch64.cmake $O/ffmpeg-aarch64
bundle
