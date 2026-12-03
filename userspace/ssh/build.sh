#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the headset's SSH bundle (oqvr-ssh.tar.xz): static dropbear and nft in a pinned Alpine container (rootless
# podman; arm64 under qemu), the oqvr-ssh script and the wlan0 rule set.
#   userspace/ssh/build.sh bin                      sources (sha256-checked), aarch64 and x86_64 binaries
#   HOST_NET=A.B.C.D/N userspace/ssh/build.sh bundle  OUT/oqvr-ssh.tar.xz
# Environment:
#   HOST_NET     the host subnet allowed to reach dropbear, routed via the Wi-Fi gateway (required for bundle)
#   OUT          output directory (default: userspace/ssh/out)
#   IMAGE        build image (default: Alpine 3.24, pinned by digest)
#   BUILD_JOBS   parallel jobs (default: nproc)
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-$HERE/out}
IMAGE=${IMAGE:-docker.io/library/alpine@sha256:be2656061b536c1883c4034790e21d0a09c5aaaf51968b89368a3c0371ea2c9a}

fetch() {
	mkdir -p "$OUT/src"
	grep -v '^#' "$HERE/SOURCES" | while read -r sha file url; do
		[ -n "$sha" ] || continue
		if [ ! -f "$OUT/src/$file" ]; then
			curl -sfL -o "$OUT/src/$file.part" "$url" && mv "$OUT/src/$file.part" "$OUT/src/$file"
		fi
		echo "$sha  $OUT/src/$file" | sha256sum -c >/dev/null 2>&1 || { echo "error: $file is not $sha" >&2; exit 1; }
	done
}

bin_arch() {
	mkdir -p "$OUT/bin"
	podman run --rm --pull=missing --arch "$1" -e IMAGE_REF="$IMAGE" -e BUILD_JOBS="${BUILD_JOBS:-$(nproc)}" \
		-v "$OUT/src":/src:ro -v "$HERE":/recipe:ro -v "$OUT/bin":/out "$IMAGE" sh /recipe/in-container.sh \
		> "$OUT/build-$1.log" 2>&1 || { tail -n 30 "$OUT/build-$1.log" >&2; exit 1; }
	tail -n 4 "$OUT/build-$1.log"
}

case "${1:-}" in
bin) fetch; bin_arch amd64; bin_arch arm64 ;;
bundle)
	: "${HOST_NET:?set HOST_NET to the host subnet, e.g. 192.168.1.0/24}"
	python3 -I "$HERE/bundle.py" --bin "$OUT/bin/aarch64" --host-net "$HOST_NET" --image "$IMAGE" --out "$OUT" ;;
*) echo "usage: $0 bin|bundle" >&2; exit 1 ;;
esac
