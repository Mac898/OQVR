#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs inside the pinned x86_64 Debian container started by build.sh: Turnip cross-built for aarch64, the bundle
# tree and a reproducible tarball.
# Mounts: /mesa (Mesa git checkout, read-only), /recipe (this directory, read-only), /out (output).
# Environment: MESA_COMMIT (the commit to build), IMAGE_REF (recorded only), BUILD_JOBS, DEBIAN_SNAPSHOT.
set -eu
export DEBIAN_FRONTEND=noninteractive LC_ALL=C TZ=UTC
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1700000000}
# Mesa's Python generators iterate sets and dicts: a fixed hash seed makes their output (and the driver) reproducible.
export PYTHONHASHSEED=0
JOBS=${BUILD_JOBS:-$(nproc)}
O=/out
BUNDLE=turnip
TRIPLE=aarch64-linux-gnu
# Debian as it stood when the pinned image was made (snapshot.debian.org), so a rebuild gets the same toolchain
# and the same arm64 glibc, which the Monado and WiVRn bundles carry on. YYYYMMDDTHHMMSSZ picks another time;
# "live" uses the image's own mirrors.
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
		build-essential gcc-$TRIPLE g++-$TRIPLE binutils-$TRIPLE libc6-dev:arm64 linux-libc-dev:arm64 \
		libdrm-dev:arm64 libdrm2:arm64 zlib1g-dev:arm64 \
		meson ninja-build pkgconf python3 python3-mako python3-yaml python3-packaging python3-ply \
		bison flex glslang-tools git ca-certificates file xz-utils >/dev/null
}

# A clean tree of exactly MESA_COMMIT (git archive), so local edits in the checkout never reach the build.
export_mesa() {
	git config --global --add safe.directory /mesa
	git -C /mesa cat-file -e "$MESA_COMMIT^{commit}" || { echo "error: $MESA_COMMIT not in /mesa" >&2; exit 1; }
	if [ ! -f $O/mesa-src/.commit ] || [ "$(cat $O/mesa-src/.commit)" != "$MESA_COMMIT" ]; then
		rm -rf $O/mesa-src $O/build-mesa
		mkdir -p $O/mesa-src
		git -C /mesa archive --format=tar "$MESA_COMMIT" | tar -x -C $O/mesa-src
		echo "$MESA_COMMIT" > $O/mesa-src/.commit
	fi
}

cross_file() {
	cat > $O/cross-aarch64.txt <<EOF
[binaries]
c = '$TRIPLE-gcc'
cpp = '$TRIPLE-g++'
ar = '$TRIPLE-ar'
strip = '$TRIPLE-strip'
pkg-config = 'pkg-config'

[properties]
pkg_config_libdir = ['/usr/lib/$TRIPLE/pkgconfig', '/usr/share/pkgconfig']

[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'armv8-a'
endian = 'little'
EOF
}

build_mesa() {
	export MESA_GIT_SHA1_OVERRIDE=$MESA_COMMIT
	# Turnip only (msm), no GL, no LLVM, no shader cache on disk; zlib is required by freedreno.
	# libstdc++ and libgcc are linked statically into the driver, so it needs only glibc, libdrm and zlib.
	opts="--buildtype=release -Db_ndebug=true
		-Dvulkan-drivers=freedreno -Dfreedreno-kmds=msm -Dgallium-drivers= -Dplatforms=
		-Dopengl=false -Dgles1=disabled -Dgles2=disabled -Degl=disabled -Dglx=disabled -Dgbm=disabled
		-Dglvnd=disabled -Dllvm=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled
		-Dzstd=disabled -Dzlib=enabled -Dshader-cache=disabled -Dexpat=disabled -Dxmlconfig=disabled
		-Dvulkan-layers= -Dvideo-codecs= -Ddisplay-info=disabled -Dspirv-tools=disabled -Dperfetto=false
		-Dvulkan-beta=false -Dbuild-tests=false
		-Dtu-build-id=$MESA_COMMIT"
	pfx="-ffile-prefix-map=$O/mesa-src=mesa -ffile-prefix-map=$O/build-mesa=build"
	stamp="$opts PYTHONHASHSEED=$PYTHONHASHSEED"
	if [ ! -f $O/build-mesa/build.ninja ] || [ "$(cat $O/build-mesa/.opts 2>/dev/null)" != "$stamp" ]; then
		rm -rf $O/build-mesa
		# shellcheck disable=SC2086
		meson setup $O/build-mesa $O/mesa-src --cross-file $O/cross-aarch64.txt --wrap-mode=nodownload \
			$opts -Dc_args="$pfx" -Dcpp_args="$pfx" \
			-Dcpp_link_args="['-static-libstdc++','-static-libgcc']" >$O/meson-setup.log 2>&1 \
			|| { tail -n 40 $O/meson-setup.log; exit 1; }
		echo "$stamp" > $O/build-mesa/.opts
	fi
	ninja -C $O/build-mesa -j "$JOBS" src/freedreno/vulkan/libvulkan_freedreno.so >$O/ninja.log 2>&1 \
		|| { grep -B2 -A12 -m3 'error' $O/ninja.log | head -n 60; exit 1; }
}

needed() {
	$TRIPLE-readelf -d "$1" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'
}

bundle() {
	B=$O/bundle/$BUNDLE
	rm -rf $O/bundle
	mkdir -p $B/lib $B/share
	cp $O/build-mesa/src/freedreno/vulkan/libvulkan_freedreno.so $B/lib/
	$TRIPLE-strip --strip-unneeded $B/lib/libvulkan_freedreno.so
	# Debian's arm64 glibc and libdrm (the cross toolchain's own glibc is the same version).
	for l in ld-linux-aarch64.so.1 libc.so.6 libm.so.6 libdrm.so.2 libz.so.1; do
		cp -L /usr/lib/$TRIPLE/$l $B/lib/$l
	done
	miss=0
	for f in $B/lib/*; do
		for n in $(needed "$f"); do
			[ -f "$B/lib/$n" ] || { echo "error: $f needs $n, not in the bundle" >&2; miss=1; }
		done
	done
	[ $miss = 0 ]
	chmod 755 $B/lib/*.so*
	# The loader resolves a relative library_path against the manifest's directory, so the bundle can live anywhere.
	hv=$(sed -n 's/^#define VK_HEADER_VERSION \([0-9]*\)$/\1/p' $O/mesa-src/include/vulkan/vulkan_core.h)
	cat > $B/share/turnip_icd.json <<EOF
{
    "file_format_version": "1.0.1",
    "ICD": {
        "library_path": "../lib/libvulkan_freedreno.so",
        "api_version": "1.4.$hv"
    }
}
EOF
	chmod 644 $B/share/turnip_icd.json
	{
		echo "turnip bundle: Mesa Turnip (freedreno Vulkan, msm only), aarch64 glibc"
		echo "mesa_commit $MESA_COMMIT"
		echo "mesa_version $(cat $O/mesa-src/VERSION)"
		echo "image $IMAGE_REF"
		echo "debian snapshot $DEBIAN_SNAPSHOT"
		echo "packages:"
		dpkg-query -W -f '  ${Package}:${Architecture} ${Version}\n' gcc-$TRIPLE g++-$TRIPLE libc6:arm64 \
			libdrm2:arm64 zlib1g:arm64 meson ninja-build python3-mako
		echo "files:"
		(cd $B && find lib share -type f | sort | xargs sha256sum | sed 's/^/  /')
	} > $B/BUILD-INFO.txt
	# Checked from the bundle's parent directory before use: sha256sum -c turnip/SHA256SUMS.
	(cd $O/bundle && find $BUNDLE/lib $BUNDLE/share -type f | sort | xargs sha256sum) > $B/SHA256SUMS
	# Sorted names, fixed mtime and owner; xz with CRC32, which BusyBox unxz reads.
	find $O/bundle -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
	tar --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner \
		-C $O/bundle -cf - $BUNDLE | xz -6 --check=crc32 -T1 > $O/$BUNDLE.tar.xz
	cd $O
	sha256sum $BUNDLE.tar.xz bundle/$BUNDLE/SHA256SUMS bundle/$BUNDLE/lib/libvulkan_freedreno.so
}

packages
export_mesa
cross_file
build_mesa
bundle
