#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the two static aarch64 tools the initramfs needs (BusyBox and kexec-tools)
# rootlessly in an emulated arm64 Alpine container (podman + qemu binfmt).
#
#   initramfs/build-static-tools.sh [OUTDIR]
#
# Output (default initramfs/out/static/): busybox, kexec, busybox.applets (the built
# `busybox --list`), build-info.txt (versions, tarball and binary sha256). These are
# the defaults of build.py's --busybox and --kexec.
#
# Env: BUILD_IMAGE   container image (default alpine:3.24 pinned by digest, so the base never moves)
#      BUILD_JOBS    make -j (default 4)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE/out/static}
IMAGE=${BUILD_IMAGE:-docker.io/library/alpine:3.24@sha256:be2656061b536c1883c4034790e21d0a09c5aaaf51968b89368a3c0371ea2c9a}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
podman run --rm --arch arm64 --pull=missing \
	-e BUILD_JOBS="${BUILD_JOBS:-4}" -e ALPINE_BRANCH="${ALPINE_BRANCH:-}" \
	-v "$HERE:/recipe:ro,Z" -v "$OUT:/out:Z" \
	"$IMAGE" /bin/sh /recipe/build-static-tools-in-container.sh
echo "built static tools in $OUT:"
ls -l "$OUT"
