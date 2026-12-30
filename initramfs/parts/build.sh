#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# build.sh OUT: oqvr-parts as one static program. CC is the compiler (default aarch64-linux-gnu-gcc), CFLAGS are added;
# STATIC= links it for a debugging build.
set -eu
[ $# = 1 ] || { echo "usage: build.sh OUT" >&2; exit 1; }
cd "$(dirname "$0")"
# shellcheck disable=SC2086
${CC:-aarch64-linux-gnu-gcc} -std=gnu11 -O2 -Wall -Wextra -Werror ${STATIC--static} ${CFLAGS:-} -o "$1" \
	main.c dev.c super.c ext4.c fat.c hash.c system.c
