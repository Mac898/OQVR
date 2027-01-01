#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the starter and the power-on choice's own program, static for arm64.
#   starter/build.sh OUT_DIR
#   CC, CFLAGS     another compiler, more flags (-DSTARTER_TEST: the test build)
set -eu
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "${1:?usage: starter/build.sh OUT_DIR}"
out=$(cd "$1" && pwd)
flags="-std=gnu11 -Os -static -s -Wall -Wextra -Werror -D_GNU_SOURCE ${CFLAGS:-}"
cd "$here"
# shellcheck disable=SC2086
${CC:-aarch64-linux-gnu-gcc} $flags -o "$out/starter" \
	main.c util.c choice.c recovery.c slot.c tree.c secure.c display.c usb.c power.c report.c
# shellcheck disable=SC2086
${CC:-aarch64-linux-gnu-gcc} $flags -DCHOICE_MAIN -o "$out/oqvr-choice" choice.c
