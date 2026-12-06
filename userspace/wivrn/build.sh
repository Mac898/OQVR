#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the WiVRn streaming client for the headset: upstream WIVRN_COMMIT with patches/series applied, built as a
# native Linux OpenXR application (V4L2 hardware decoder, FFmpeg software fallback) and cross-compiled for aarch64
# in a pinned Debian container (rootless podman), bundled with the Monado runtime, Vulkan loader, Turnip, glibc and
# camera control program of the ../monado bundle, the run script oqvr-wv-run, oqvr-vol and the decoder benchmark.
#   userspace/wivrn/build.sh     -> OUT/oqvr-wv.tar.xz and OUT/bundle/wv/ (the root image's /opt/oqvr/wv)
# Environment:
#   OQVR_BUILD_WIVRN_SRC  WiVRn git checkout that has WIVRN_COMMIT (default: OUT/wivrn, fetched shallow when
#                missing)
#   WIVRN_PATCHED  a commit of OQVR_BUILD_WIVRN_SRC that already has the series (a development branch): built as it
#                is instead of WIVRN_COMMIT plus patches/; WIVRN_PATCHED_DESC is its version string
#   MONADO       Monado bundle directory (default: userspace/monado/out/bundle/monado, from ../monado/build.sh)
#   OUT          output directory (default: userspace/wivrn/out)
#   DL           download directory for the FFmpeg and KTX-Software tarballs (default: OUT/dl)
#   IMAGE        build image (default: Debian trixie, pinned by digest; the same as ../turnip and ../monado)
#   BUILD_JOBS   parallel jobs (default: nproc)
#   APT_CACHE    host directory for the downloaded .deb packages, shareable between builds (default: OUT/apt)
#   DEBIAN_SNAPSHOT  Debian archive time (default: the pinned image's; "live" for the current mirrors)
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
WIVRN_COMMIT=ea57db02f4ad5cfcd7d05d5e6d29fdd17faacdfe
WIVRN_DESC=v26.9-124-gea57db02
PATCHED=0
if [ -n "${WIVRN_PATCHED:-}" ]; then
	WIVRN_COMMIT=$WIVRN_PATCHED
	WIVRN_DESC=${WIVRN_PATCHED_DESC:-$WIVRN_PATCHED}
	PATCHED=1
fi
WIVRN_URL=https://github.com/WiVRn/WiVRn.git
OUT=${OUT:-$HERE/out}
OQVR_BUILD_WIVRN_SRC=${OQVR_BUILD_WIVRN_SRC:-$OUT/wivrn}
MONADO=${MONADO:-$HERE/../monado/out/bundle/monado}
DL=${DL:-$OUT/dl}
IMAGE=${IMAGE:-docker.io/library/debian@sha256:e2914ec98e08b24b4cee3cefcb9f90dfb5519f8d215a2ccf0c9a49b10b6e43de}

[ -f "$MONADO/SHA256SUMS" ] || { echo "error: no Monado bundle at $MONADO (run userspace/monado/build.sh)" >&2; exit 1; }
MONADO=$(cd "$MONADO" && pwd)
mkdir -p "$OUT" "$DL"
if ! git -C "$OQVR_BUILD_WIVRN_SRC" cat-file -e "$WIVRN_COMMIT^{commit}" 2>/dev/null; then
	git init -q "$OQVR_BUILD_WIVRN_SRC"
	git -C "$OQVR_BUILD_WIVRN_SRC" fetch -q --depth 1 "$WIVRN_URL" "$WIVRN_COMMIT"
fi
download() {  # URL, file name in DL; the sha256 is checked in the container
	[ -f "$DL/$2" ] && return 0
	curl -sSfL -o "$DL/$2.part" "$1"
	mv "$DL/$2.part" "$DL/$2"
}
download https://ffmpeg.org/releases/ffmpeg-7.1.2.tar.xz ffmpeg-7.1.2.tar.xz
download https://github.com/KhronosGroup/KTX-Software/archive/refs/tags/v4.4.2.tar.gz KTX-Software-4.4.2.tar.gz
OUT=$(cd "$OUT" && pwd)
DL=$(cd "$DL" && pwd)
set --
if [ -n "${APT_CACHE:-}" ]; then
	mkdir -p "$APT_CACHE"
	set -- -v "$(cd "$APT_CACHE" && pwd)":/cache/apt -e APT_CACHE=/cache/apt
fi
podman run --rm --pull=missing "$@" -e WIVRN_COMMIT="$WIVRN_COMMIT" -e WIVRN_DESC="$WIVRN_DESC" -e WIVRN_PATCHED=$PATCHED \
	-e IMAGE_REF="$IMAGE" -e DEBIAN_SNAPSHOT="${DEBIAN_SNAPSHOT:-}" -e BUILD_JOBS="${BUILD_JOBS:-$(nproc)}" \
	-v "$OQVR_BUILD_WIVRN_SRC":/wivrn:ro -v "$HERE":/recipe:ro -v "$MONADO":/monado:ro -v "$DL":/dl:ro -v "$OUT":/out \
	"$IMAGE" sh /recipe/in-container.sh
