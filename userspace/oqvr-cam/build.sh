#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Build oqvr-cam as a static aarch64 binary.
#   KSRC=<linux 6.18 tree> userspace/oqvr-cam/build.sh    -> OUT/oqvr-cam, OUT/SHA256SUMS
# Environment:
#   KSRC   Linux 6.18 source tree for the uapi headers (required; the kernel/build.sh source tree works)
#   OUT    output directory (default: userspace/oqvr-cam/out)
#   CROSS  cross prefix (default: aarch64-linux-gnu-)
# The binary is reproducible: stripped, no build id, source paths mapped.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
: "${KSRC:?set KSRC to a Linux 6.18 source tree}"
OUT=${OUT:-$HERE/out}
CROSS=${CROSS:-aarch64-linux-gnu-}
UAPI=$OUT/uapi/include

mkdir -p "$OUT"
if [ ! -f "$UAPI/linux/media.h" ]; then
	make -s -C "$KSRC" ARCH=arm64 O="$OUT/khdr" INSTALL_HDR_PATH="$OUT/uapi" headers_install
fi
"${CROSS}gcc" -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -static -s -Wl,--build-id=none \
	-ffile-prefix-map="$HERE"=. -I"$UAPI" -I"$HERE" -o "$OUT/oqvr-cam" "$HERE/oqvr-cam.c"
if command -v qemu-aarch64 >/dev/null 2>&1; then
	qemu-aarch64 "$OUT/oqvr-cam" --selftest
fi
(cd "$OUT" && sha256sum oqvr-cam > SHA256SUMS && cat SHA256SUMS)
