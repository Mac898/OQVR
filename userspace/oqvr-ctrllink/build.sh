#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build oqvr-ctrllink as a static aarch64 binary in a pinned Ubuntu container (rootless podman, x86_64 host,
# cross-compiled), then run its self-test under qemu.
#   userspace/oqvr-ctrllink/build.sh          -> OUT/oqvr-ctrllink, OUT/SHA256SUMS, OUT/TOOLCHAIN.txt
#   userspace/oqvr-ctrllink/build.sh test     host self-test with ASan/UBSan (host gcc; nothing for the headset)
# Environment:
#   OUT              output directory (default: userspace/oqvr-ctrllink/out)
#   IMAGE            build image (default: Ubuntu 26.04, pinned by digest)
#   UBUNTU_SNAPSHOT  the Ubuntu archive snapshot the toolchain comes from (default below)
#   APT_CACHE        host directory for the downloaded .deb packages, shareable between builds (default: none)
# The binary is reproducible: stripped, no build id, source paths mapped; TOOLCHAIN.txt names the packages used.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-$HERE/out}
IMAGE=${IMAGE:-docker.io/library/ubuntu@sha256:59ece4bf6b7ecc5850550e13c2703fd252715fa4b0108bddb402651f68274c4c}
UBUNTU_SNAPSHOT=${UBUNTU_SNAPSHOT:-20261205T000000Z}
SRCS="oqvr-ctrllink.c ctrllink_proto.h"

build() {
	mkdir -p "$OUT"
	OUT=$(cd "$OUT" && pwd)
	src=$(mktemp -d "$OUT/.src.XXXXXX")
	trap 'rm -rf "$src"' EXIT
	for f in $SRCS in-container.sh; do cp "$HERE/$f" "$src/"; done
	set --
	if [ -n "${APT_CACHE:-}" ]; then
		mkdir -p "$APT_CACHE"
		set -- -v "$(cd "$APT_CACHE" && pwd)":/cache/apt -e APT_CACHE=/cache/apt
	fi
	rm -f "$OUT/oqvr-ctrllink" "$OUT/SHA256SUMS"
	podman run --rm --pull=missing --arch amd64 -e IMAGE_REF="$IMAGE" -e UBUNTU_SNAPSHOT="$UBUNTU_SNAPSHOT" "$@" \
		-v "$src":/src:ro -v "$OUT":/out "$IMAGE" sh /src/in-container.sh > "$OUT/build.log" 2>&1 ||
		{ tail -n 30 "$OUT/build.log" >&2; exit 1; }
	cat "$OUT/TOOLCHAIN.txt"
	if command -v qemu-aarch64 >/dev/null 2>&1; then
		qemu-aarch64 "$OUT/oqvr-ctrllink" --selftest
	elif command -v qemu-aarch64-static >/dev/null 2>&1; then
		qemu-aarch64-static "$OUT/oqvr-ctrllink" --selftest
	else
		echo "self-test skipped: no qemu-aarch64"
	fi
	(cd "$OUT" && sha256sum oqvr-ctrllink > SHA256SUMS && cat SHA256SUMS)
}

hosttest() {
	mkdir -p "$OUT"
	gcc -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -g -fsanitize=address,undefined -I"$HERE" \
		-o "$OUT/ctrllink-host" "$HERE/oqvr-ctrllink.c" -lm
	"$OUT/ctrllink-host" --selftest
}

case "${1:-build}" in
build) build ;;
test) hosttest ;;
*) echo "usage: $0 [build|test]" >&2; exit 1 ;;
esac
