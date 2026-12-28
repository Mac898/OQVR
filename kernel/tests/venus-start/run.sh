#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC: takes the video codec driver's start (venus_start and what it calls, down to the loader) out of a kernel
# tree with the series applied, unchanged, and starts it against a simulated core and firmware (test.c) that answers,
# answers late, stays silent, reports an error or can't be shut down. Exits non-zero on any failure.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
V=${1:?usage: run.sh KSRC}/drivers/media/platform/qcom/venus
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
fn() { awk -v f="$2(" '!on && /^(static|int|void)/ && index($0, f) { on = 1 } on { print } on && /^}/ { exit }' "$V/$1"; }
{
	fn firmware.c venus_load_and_start
	fn firmware.c venus_boot
	fn hfi.c hfi_core_init
	fn core.c venus_start_once
	fn core.c venus_start
} > "$W/code.h"
${CC:-cc} -std=gnu11 -O1 -g -Wall -fsanitize=address,undefined -fno-sanitize-recover=all -I "$W" -o "$W/t" "$HERE/test.c"
"$W/t"
