#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build Mesa's Turnip Vulkan driver (Adreno 650, msm) for the headset, cross-compiled for aarch64 in a pinned
# Debian container (rootless podman), together with the glibc, libdrm and zlib it runs on.
#   userspace/turnip/build.sh     -> OUT/turnip.tar.xz and OUT/bundle/turnip/
# Environment:
#   MESA_SRC     Mesa git checkout that has MESA_COMMIT (default: OUT/mesa, fetched shallow when missing)
#   OUT          output directory (default: userspace/turnip/out)
#   IMAGE        build image (default: Debian trixie, pinned by digest)
#   BUILD_JOBS   parallel jobs (default: nproc)
#   APT_CACHE    host directory for the downloaded .deb packages, shareable between builds (default: OUT/apt)
#   DEBIAN_SNAPSHOT  Debian archive time (default: the pinned image's; "live" for the current mirrors)
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
MESA_COMMIT=bffd91947efc1932da99aca69fc540d6d4201b0c
MESA_URL=https://gitlab.freedesktop.org/mesa/mesa.git
OUT=${OUT:-$HERE/out}
MESA_SRC=${MESA_SRC:-$OUT/mesa}
IMAGE=${IMAGE:-docker.io/library/debian@sha256:e2914ec98e08b24b4cee3cefcb9f90dfb5519f8d215a2ccf0c9a49b10b6e43de}

mkdir -p "$OUT"
if ! git -C "$MESA_SRC" cat-file -e "$MESA_COMMIT^{commit}" 2>/dev/null; then
	git init -q "$MESA_SRC"
	git -C "$MESA_SRC" fetch -q --depth 1 "$MESA_URL" "$MESA_COMMIT"
fi
OUT=$(cd "$OUT" && pwd)
set --
if [ -n "${APT_CACHE:-}" ]; then
	mkdir -p "$APT_CACHE"
	set -- -v "$(cd "$APT_CACHE" && pwd)":/cache/apt -e APT_CACHE=/cache/apt
fi
podman run --rm --pull=missing "$@" -e MESA_COMMIT="$MESA_COMMIT" -e IMAGE_REF="$IMAGE" \
	-e DEBIAN_SNAPSHOT="${DEBIAN_SNAPSHOT:-}" -e BUILD_JOBS="${BUILD_JOBS:-$(nproc)}" \
	-v "$MESA_SRC":/mesa:ro -v "$HERE":/recipe:ro -v "$OUT":/out \
	"$IMAGE" sh /recipe/in-container.sh
