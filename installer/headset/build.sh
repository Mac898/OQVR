#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# build.sh OUT: oqvr-store as one static program. CC is the compiler (default aarch64-linux-gnu-gcc), CFLAGS are added.
set -eu
[ $# = 1 ] || { echo "usage: build.sh OUT" >&2; exit 1; }
cd "$(dirname "$0")"
CC=${CC:-aarch64-linux-gnu-gcc}
# tweetnacl.c is the published file with a comment at the top: it shifts negative numbers (-fwrapv) and is not free of warnings
$CC -O2 -fwrapv -w -c -o "$1.nacl.o" tweetnacl.c
trap 'rm -f "$1.nacl.o"' EXIT
$CC -O2 -std=gnu11 -Wall -Wextra -Werror -static ${CFLAGS:-} -o "$1" main.c io.c sha256.c gpt.c image.c backup.c "$1.nacl.o"
