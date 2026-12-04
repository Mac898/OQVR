#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build Monado for the headset: upstream MONADO_COMMIT with patches/series applied and the oqvr-xrtest client,
# cross-built for aarch64 in a pinned Debian container (rootless podman), bundled with the Turnip build from
# ../turnip. Ceres Solver (for the controllers' LED tracking) is built from its release tarball and linked in
# statically.
#   userspace/monado/build.sh     -> OUT/monado.tar.xz and OUT/bundle/monado/
# Environment:
#   MONADO_SRC   Monado git checkout that has MONADO_COMMIT (default: OUT/monado, fetched shallow when missing)
#   TURNIP       Turnip bundle directory (default: userspace/turnip/out/bundle/turnip, from ../turnip/build.sh)
#   OUT          output directory (default: userspace/monado/out)
#   DL           download directory for the Ceres tarball (default: OUT/dl)
#   IMAGE        build image (default: Debian trixie, pinned by digest; the same as ../turnip)
#   BUILD_JOBS   parallel jobs (default: nproc)
#   APT_CACHE    host directory for the downloaded .deb packages, shareable between builds (default: OUT/apt)
#   DEBIAN_SNAPSHOT  Debian archive time (default: the pinned image's; "live" for the current mirrors)
#   RUNTIME      directory with a prebuilt libopenxr_monado.so of the same commit and series to bundle instead of
#                building one: the SLAM-enabled runtime from ../slam (OUT/runtime of ../slam/build.sh)
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
MONADO_COMMIT=36a2284cc7b110bd010b2b7f7dc14b8cc2b6aaf1
MONADO_URL=https://gitlab.freedesktop.org/monado/monado.git
OUT=${OUT:-$HERE/out}
MONADO_SRC=${MONADO_SRC:-$OUT/monado}
TURNIP=${TURNIP:-$HERE/../turnip/out/bundle/turnip}
DL=${DL:-$OUT/dl}
IMAGE=${IMAGE:-docker.io/library/debian@sha256:e2914ec98e08b24b4cee3cefcb9f90dfb5519f8d215a2ccf0c9a49b10b6e43de}

[ -f "$TURNIP/SHA256SUMS" ] || { echo "error: no Turnip bundle at $TURNIP (run userspace/turnip/build.sh)" >&2; exit 1; }
TURNIP=$(cd "$TURNIP" && pwd)
mkdir -p "$OUT" "$DL"
if ! git -C "$MONADO_SRC" cat-file -e "$MONADO_COMMIT^{commit}" 2>/dev/null; then
	git init -q "$MONADO_SRC"
	git -C "$MONADO_SRC" fetch -q --depth 1 "$MONADO_URL" "$MONADO_COMMIT"
fi
# The sha256 is checked in the container.
if [ ! -f "$DL/ceres-solver-2.2.0.tar.gz" ]; then
	curl -sSfL -o "$DL/ceres-solver-2.2.0.tar.gz.part" https://github.com/ceres-solver/ceres-solver/archive/refs/tags/2.2.0.tar.gz
	mv "$DL/ceres-solver-2.2.0.tar.gz.part" "$DL/ceres-solver-2.2.0.tar.gz"
fi
OUT=$(cd "$OUT" && pwd)
DL=$(cd "$DL" && pwd)
set --
if [ -n "${APT_CACHE:-}" ]; then
	mkdir -p "$APT_CACHE"
	set -- -v "$(cd "$APT_CACHE" && pwd)":/cache/apt -e APT_CACHE=/cache/apt
fi
if [ -n "${RUNTIME:-}" ]; then
	[ -f "$RUNTIME/libopenxr_monado.so" ] && [ -f "$RUNTIME/BUILD-INFO.txt" ] \
		|| { echo "error: no libopenxr_monado.so and BUILD-INFO.txt in $RUNTIME" >&2; exit 1; }
	set -- "$@" -v "$(cd "$RUNTIME" && pwd)":/runtime:ro -e RUNTIME=/runtime
fi
podman run --rm --pull=missing "$@" -e MONADO_COMMIT="$MONADO_COMMIT" -e IMAGE_REF="$IMAGE" \
	-e DEBIAN_SNAPSHOT="${DEBIAN_SNAPSHOT:-}" -e BUILD_JOBS="${BUILD_JOBS:-$(nproc)}" \
	-v "$MONADO_SRC":/monado:ro -v "$HERE":/recipe:ro -v "$TURNIP":/turnip:ro -v "$DL":/dl:ro -v "$OUT":/out \
	"$IMAGE" sh /recipe/in-container.sh
