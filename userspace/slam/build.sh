#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the SLAM add-on for the headset's 6DoF head tracking: Basalt's VIT library (libbasalt.so, the Monado fork of
# Basalt) with OpenCV linked in statically, and the SLAM-enabled Monado runtime it pairs with (upstream
# MONADO_COMMIT with ../monado/patches/series), cross-built for aarch64 in a pinned Debian container (rootless
# podman).
#   userspace/slam/build.sh     -> OUT/oqvr-slam.tar.xz, OUT/bundle/slam/ and OUT/runtime/libopenxr_monado.so
# The runtime goes into the Monado bundle: RUNTIME=OUT/runtime userspace/monado/build.sh.
# Environment:
#   BASALT_SRC   Basalt git checkout (default: OUT/basalt). The commit and the submodules the library needs are
#                fetched shallow into it when missing; a recursive clone of BASALT_URL works as is.
#   MONADO_SRC   Monado git checkout that has MONADO_COMMIT (default: OUT/monado, fetched shallow when missing;
#                userspace/monado/out/monado once ../monado has been built)
#   OUT          output directory (default: userspace/slam/out)
#   DL           download directory for the OpenCV and Ceres tarballs (default: OUT/dl)
#   IMAGE        build image (default: Debian trixie, pinned by digest; the same as ../turnip and ../monado)
#   BUILD_JOBS   parallel jobs (default: nproc)
#   APT_CACHE    host directory for the downloaded .deb packages, shareable between builds (default: OUT/apt)
#   DEBIAN_SNAPSHOT  Debian archive time (default: the pinned image's; "live" for the current mirrors)
#   VITCHECK     1 (default): load the built libbasalt.so under qemu-user and feed it a second of synthetic
#                camera and IMU data; 0 skips it
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
BASALT_COMMIT=df6e970c8da7636eb401a09e3317fbeaaf829b9a
BASALT_URL=https://gitlab.freedesktop.org/mateosss/basalt.git
# The submodules the VIT library builds from; their commits come from Basalt's own tree.
BASALT_SUBS="thirdparty/basalt-headers thirdparty/opengv thirdparty/CLI11 thirdparty/magic_enum
thirdparty/basalt-headers/thirdparty/Sophus thirdparty/basalt-headers/thirdparty/cereal
thirdparty/basalt-headers/thirdparty/eigen"
MONADO_COMMIT=$(sed -n 's/^MONADO_COMMIT=//p' "$HERE/../monado/build.sh")
MONADO_URL=https://gitlab.freedesktop.org/monado/monado.git
OPENCV_URL=https://github.com/opencv/opencv/archive/refs/tags/4.10.0.tar.gz
CERES_URL=https://github.com/ceres-solver/ceres-solver/archive/refs/tags/2.2.0.tar.gz
OUT=${OUT:-$HERE/out}
BASALT_SRC=${BASALT_SRC:-$OUT/basalt}
MONADO_SRC=${MONADO_SRC:-$OUT/monado}
DL=${DL:-$OUT/dl}
IMAGE=${IMAGE:-docker.io/library/debian@sha256:e2914ec98e08b24b4cee3cefcb9f90dfb5519f8d215a2ccf0c9a49b10b6e43de}

[ -n "$MONADO_COMMIT" ] || { echo "error: no MONADO_COMMIT in ../monado/build.sh" >&2; exit 1; }
mkdir -p "$OUT" "$DL"

# Is $1 the top of its own git repository (not a directory inside another one)?
own_repo() {
	[ -d "$1" ] && [ "$(git -C "$1" rev-parse --show-toplevel 2>/dev/null)" = "$(cd "$1" && pwd -P)" ]
}

# $1 checkout, $2 commit, $3 URL: fetch the commit shallow unless the checkout has it.
need_commit() {
	if own_repo "$1" && git -C "$1" cat-file -e "$2^{commit}" 2>/dev/null; then
		return 0
	fi
	mkdir -p "$1"
	own_repo "$1" || git init -q "$1"
	git -C "$1" fetch -q --depth 1 "$3" "$2"
}

# The submodule at path $2 of the checkout $1 at commit $3: its commit and URL, from that commit's tree.
sub_commit() {
	git -C "$1" ls-tree "$3" "$2" | awk '$2 == "commit" {print $3}'
}
sub_url() {
	git -C "$1" show "$3:.gitmodules" > "$OUT/.gitmodules.tmp"
	name=$(git config -f "$OUT/.gitmodules.tmp" --get-regexp '^submodule\..*\.path$' \
		| awk -v p="$2" '$2 == p {sub(/^submodule\./, "", $1); sub(/\.path$/, "", $1); print $1}')
	git config -f "$OUT/.gitmodules.tmp" "submodule.$name.url"
	rm -f "$OUT/.gitmodules.tmp"
}

need_commit "$BASALT_SRC" "$BASALT_COMMIT" "$BASALT_URL"
for s in $BASALT_SUBS; do
	# A nested submodule is looked up in its parent submodule (thirdparty/basalt-headers).
	case $s in
	thirdparty/basalt-headers/*) top=$BASALT_SRC/thirdparty/basalt-headers; rel=${s#thirdparty/basalt-headers/}
		topc=$(sub_commit "$BASALT_SRC" thirdparty/basalt-headers "$BASALT_COMMIT") ;;
	*) top=$BASALT_SRC; rel=$s; topc=$BASALT_COMMIT ;;
	esac
	c=$(sub_commit "$top" "$rel" "$topc")
	[ -n "$c" ] || { echo "error: no submodule $rel in $top at $topc" >&2; exit 1; }
	need_commit "$BASALT_SRC/$s" "$c" "$(sub_url "$top" "$rel" "$topc")"
done
need_commit "$MONADO_SRC" "$MONADO_COMMIT" "$MONADO_URL"

# The sha256 of each tarball is checked in the container.
for u in "$OPENCV_URL opencv-4.10.0.tar.gz" "$CERES_URL ceres-solver-2.2.0.tar.gz"; do
	set -- $u
	if [ ! -f "$DL/$2" ]; then
		curl -sSfL -o "$DL/$2.part" "$1"
		mv "$DL/$2.part" "$DL/$2"
	fi
done

OUT=$(cd "$OUT" && pwd)
DL=$(cd "$DL" && pwd)
BASALT_SRC=$(cd "$BASALT_SRC" && pwd)
MONADO_SRC=$(cd "$MONADO_SRC" && pwd)
set --
if [ -n "${APT_CACHE:-}" ]; then
	mkdir -p "$APT_CACHE"
	set -- -v "$(cd "$APT_CACHE" && pwd)":/cache/apt -e APT_CACHE=/cache/apt
fi
podman run --rm --pull=missing "$@" -e BASALT_COMMIT="$BASALT_COMMIT" -e BASALT_SUBS="$BASALT_SUBS" \
	-e MONADO_COMMIT="$MONADO_COMMIT" -e IMAGE_REF="$IMAGE" -e DEBIAN_SNAPSHOT="${DEBIAN_SNAPSHOT:-}" \
	-e BUILD_JOBS="${BUILD_JOBS:-$(nproc)}" -e VITCHECK="${VITCHECK:-1}" \
	-v "$BASALT_SRC":/basalt:ro -v "$MONADO_SRC":/monado:ro -v "$HERE":/recipe:ro \
	-v "$HERE/../monado/patches":/patches:ro -v "$DL":/dl:ro -v "$OUT":/out \
	"$IMAGE" sh /recipe/in-container.sh
