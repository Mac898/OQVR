#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build oqvr-menud (the in-headset menus' backend, oqvr-menud.c) as a small static aarch64 binary for the initramfs,
# with musl in the same emulated arm64 Alpine container as build-static-tools.sh (podman + qemu binfmt). A glibc
# static build is about 600 KB and does not fit the initramfs's 2 MiB; the musl one is a few tens of KB.
#
#   initramfs/build-oqvr-menud.sh [OUTDIR]
#
# Output (default initramfs/out/static/): oqvr-menud, oqvr-menud.build-info.txt (compiler, flags, sha256): the file
# build.py --menud puts in the initramfs as /bin/oqvr-menud. Same image and same apk versions give
# the same bytes (no build id, no paths).
#
# Env: BUILD_IMAGE   container image (default alpine:3.24 pinned by digest, as build-static-tools.sh)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE/out/static}
IMAGE=${BUILD_IMAGE:-docker.io/library/alpine:3.24@sha256:be2656061b536c1883c4034790e21d0a09c5aaaf51968b89368a3c0371ea2c9a}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
podman run --rm --arch arm64 --pull=missing -e ALPINE_BRANCH="${ALPINE_BRANCH:-}" \
	-v "$HERE:/recipe:ro,Z" -v "$OUT:/out:Z" "$IMAGE" /bin/sh -euc '
		BRANCH=${ALPINE_BRANCH:-v$(cut -d. -f1,2 /etc/alpine-release)}
		M=https://dl-cdn.alpinelinux.org/alpine
		printf "%s\n" "$M/$BRANCH/main" "$M/$BRANCH/community" > /etc/apk/repositories
		apk add --no-cache gcc musl-dev linux-headers >/dev/null
		mkdir -p /build && cp /recipe/oqvr-menud.c /build/ && cd /build
		CF="-std=gnu11 -Os -Wall -Wextra -Werror -Wno-unused-parameter"
		gcc $CF -static -s -Wl,--build-id=none -ffunction-sections -fdata-sections -Wl,--gc-sections \
			-o /out/oqvr-menud oqvr-menud.c
		/out/oqvr-menud --selftest
		{
			echo "built in $(cat /etc/alpine-release 2>/dev/null) $(uname -m)"
			echo "flags: $CF -static -s -Wl,--build-id=none -ffunction-sections -fdata-sections -Wl,--gc-sections"
			echo "toolchain: $(apk info -v 2>/dev/null | grep -E "^(gcc|musl-dev|binutils|linux-headers)-" | sort | tr "\n" " ")"
			sha256sum /recipe/oqvr-menud.c | sed "s| /recipe/| |"
			sha256sum /out/oqvr-menud | sed "s| /out/| |"
		} > /out/oqvr-menud.build-info.txt'
cat "$OUT/oqvr-menud.build-info.txt"
ls -l "$OUT/oqvr-menud"
