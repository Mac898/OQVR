#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the PC's WiVRn server from the source the headset's client is built from: the upstream commit the oqvr-wivrn
# recipe names, with patches/series applied. Both then speak the same protocol. It builds in an Ubuntu 26.04
# container (rootless podman) and installs into OUT/prefix, nowhere else.
#
#   server-build.sh               build into OUT
#   server-build.sh source DIR    only write the source to DIR (new, or from an earlier run): a git repository whose
#                                 HEAD is the patched tree
#
# The programs use the PC's own libraries, so the image must be the PC's distribution (IMAGE, Debian or Ubuntu). On any
# other, build the source by hand with WiVRn's documentation.
#
# Environment:
#   OUT          output directory (default: out/server here). The programs only run from the path they are built for.
#   WIVRN_REPO   where the upstream commit is fetched from (default: WiVRn on GitHub; a local clone works)
#   WIVRN_REF    build this tag, branch or full commit of WIVRN_REPO as it is instead, without the series
#   IMAGE        the build container
#   BUILD_JOBS   parallel compile jobs (default: one per CPU)
set -eu

in_container() {
	export DEBIAN_FRONTEND=noninteractive
	rm -f /etc/apt/apt.conf.d/docker-clean
	echo 'Binary::apt::APT::Keep-Downloaded-Packages "true";' > /etc/apt/apt.conf.d/91keep
	apt-get update -qq
	apt-get install -y -qq --no-install-recommends cmake ninja-build pkgconf g++ git ca-certificates python3 \
		glslang-tools spirv-tools libavahi-client-dev libavahi-glib-dev libavcodec-dev libavfilter-dev libavutil-dev \
		libswscale-dev libva-dev libdrm-dev libx264-dev libvulkan-dev libboost-locale-dev libboost-url-dev \
		libboost-iostreams-dev libbsd-dev libcap-dev libcjson-dev libcli11-dev libeigen3-dev libnotify-dev \
		libpipewire-0.3-dev libsystemd-dev libudev-dev librsvg2-dev nlohmann-json3-dev libgl-dev libgl1-mesa-dev \
		libx11-xcb-dev libxrandr-dev libxcb-randr0-dev libwayland-dev wayland-protocols mesa-common-dev \
		libusb-1.0-0-dev libhidapi-dev libssl-dev libcurl4-openssl-dev zlib1g-dev libarchive-dev libpng-dev gettext \
		glslc bsdextrautils xxd > "$OUT/apt-install.log" 2>&1 || { tail -n 30 "$OUT/apt-install.log"; exit 1; }
	cmake -S "$OUT/src" -B "$OUT/build" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
		-DCMAKE_INSTALL_PREFIX="$OUT/prefix" -DFETCHCONTENT_BASE_DIR="$OUT/fetch" -DFETCHCONTENT_QUIET=ON \
		-DGIT_DESC="$DESC" -DGIT_COMMIT="$UPSTREAM" -DENABLE_COLOURED_OUTPUT=OFF \
		-DWIVRN_BUILD_CLIENT=OFF -DWIVRN_BUILD_SERVER=ON -DWIVRN_BUILD_DASHBOARD=OFF -DWIVRN_BUILD_WIVRNCTL=ON \
		-DWIVRN_USE_NVENC=OFF -DWIVRN_USE_VAAPI=ON -DWIVRN_USE_VULKAN_ENCODE=ON -DWIVRN_USE_X264=ON \
		-DWIVRN_USE_PIPEWIRE=ON -DWIVRN_OPENXR_MANIFEST_TYPE=absolute \
		> "$OUT/cmake.log" 2>&1 || { tail -n 40 "$OUT/cmake.log"; exit 1; }
	cmake --build "$OUT/build" -j "$BUILD_JOBS" > "$OUT/ninja.log" 2>&1 \
		|| { grep -m5 -B2 -A8 error "$OUT/ninja.log" | head -n 60; exit 1; }
	rm -rf "$OUT/prefix"
	cmake --install "$OUT/build" > "$OUT/install.log" 2>&1 || { tail -n 20 "$OUT/install.log"; exit 1; }
	{
		echo "WiVRn server $DESC"
		echo "upstream $UPSTREAM"
		echo "patches $PATCHES"
		echo "source tree $TREE"
		echo "image $IMAGE"
		echo "encoders vaapi vulkan x264"
	} > "$OUT/prefix/BUILD-INFO.txt"
}

if [ "${1:-}" = in-container ]; then
	in_container
	exit
fi

HERE=$(cd "$(dirname "$0")" && pwd)
RECIPE=$HERE/../../meta-oqvr/recipes-oqvr/oqvr-wivrn/oqvr-wivrn_git.bb
WIVRN_REPO=${WIVRN_REPO:-https://github.com/WiVRn/WiVRn.git}
IMAGE=${IMAGE:-docker.io/library/ubuntu@sha256:0d5255be560e2d2ddcfbfda88549e9e815ef29e7cd7fc62183d5709e6e2963c6}

# write_source DIR: DIR becomes the source; sets UPSTREAM, DESC, PATCHES and TREE.
write_source() {
	if [ -n "${WIVRN_REF:-}" ]; then
		want=$WIVRN_REF
		DESC=$WIVRN_REF
	else
		want=$(sed -n 's/^SRCREV_wivrn = "\([0-9a-f]\{40\}\)"$/\1/p' "$RECIPE")
		DESC=$(sed -n 's/^OQVR_WIVRN_DESC ?= "\(.*\)"$/\1/p' "$RECIPE")
		[ -n "$want" ] && [ -n "$DESC" ] || { echo "error: no WiVRn commit or version in $RECIPE" >&2; exit 1; }
	fi
	if [ -e "$1" ] && [ ! -e "$1/.git/server-build" ]; then
		echo "error: $1 exists and was not written by this script" >&2
		exit 1
	fi
	rm -rf "$1"
	git init -q "$1"
	: > "$1/.git/server-build"
	git -C "$1" fetch -q --depth 1 "$WIVRN_REPO" "$want"
	git -C "$1" checkout -q --detach FETCH_HEAD
	UPSTREAM=$(git -C "$1" rev-parse HEAD)
	PATCHES=0
	if [ -z "${WIVRN_REF:-}" ]; then
		for p in $(sed 's/#.*//' "$HERE/patches/series"); do
			git -C "$1" apply --index "$HERE/patches/$p"
			PATCHES=$((PATCHES + 1))
		done
		# a fixed date: the same source is the same commit
		GIT_AUTHOR_DATE="@1000000000 +0000" GIT_COMMITTER_DATE="@1000000000 +0000" \
			git -C "$1" -c user.name=series -c user.email=series -c commit.gpgsign=false \
			commit -q --no-verify -m "$DESC: $PATCHES patches"
	fi
	TREE=$(git -C "$1" rev-parse 'HEAD^{tree}')
	echo "source: WiVRn $DESC, upstream $UPSTREAM, $PATCHES patches"
}

case "${1:-}" in
source)
	[ $# = 2 ] || { echo "usage: $0 source DIR" >&2; exit 1; }
	case $2 in /*) d=$2 ;; *) d=$PWD/$2 ;; esac
	write_source "$d"
	exit ;;
'') ;;
*) echo "usage: $0 [source DIR]" >&2; exit 1 ;;
esac

OUT=${OUT:-$HERE/out/server}
mkdir -p "$OUT/apt"
OUT=$(cd "$OUT" && pwd)
write_source "$OUT/src"
podman run --rm --pull=missing -e OUT="$OUT" -e DESC="$DESC" -e UPSTREAM="$UPSTREAM" -e PATCHES="$PATCHES" \
	-e TREE="$TREE" -e IMAGE="$IMAGE" -e BUILD_JOBS="${BUILD_JOBS:-$(nproc)}" -v "$OUT":"$OUT" \
	-v "$OUT/apt":/var/cache/apt/archives -v "$HERE/server-build.sh":/server-build.sh:ro \
	"$IMAGE" sh /server-build.sh in-container
echo "server: $OUT/prefix/bin/wivrn-server"
echo "OpenXR runtime file: $OUT/prefix/share/openxr/1/openxr_wivrn.json"
