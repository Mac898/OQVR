#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC [WIDTH HEIGHT ...]: takes what decides the decoder's picture sizes (what userspace sees, what the firmware
# is told, the check before a buffer goes to it) out of a kernel tree with the series applied, unchanged, and runs it
# (test.c). With sizes it prints their numbers instead. Exits non-zero on any failure.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
V=${1:?usage: run.sh KSRC [WIDTH HEIGHT ...]}/drivers/media/platform/qcom/venus
shift
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
# a function by name, also with its return type on a line of its own
fn() {
	awk -v f="$2" '!on && $0 ~ "^([a-z].*[ *])?" f "\\(" { on = 1; if (index($0, f) == 1) print prev }
		on { print } on && /^}/ { exit } { prev = $0 }' "$V/$1"
}
{
	grep -h '^#define HFI_COLOR_FORMAT_\|^#define HFI_INTERLACE_FRAME_PROGRESSIVE\|^#define HFI_BUFFER_OUTPUT' "$V/hfi_helper.h"
	for f in get_framesize_raw_nv12 get_framesize_nv12_ubwc_planes get_framesize_raw_nv12_ubwc get_framesize_raw_p010 \
		get_framesize_raw_p010_ubwc get_framesize_yuv420_tp10_ubwc_planes get_framesize_raw_yuv420_tp10_ubwc \
		to_hfi_raw_fmt venus_helper_get_framesz_raw venus_helper_get_framesz_opb venus_helper_get_framesz \
		venus_helper_get_opb_size session_process_buf; do
		fn helpers.c $f
	done
	grep -A1 '^#define is_.*ubwc_fmt' "$V/vdec.c" | grep -v '^--'
	for f in vdec_get_capture_size vdec_try_fmt_common vdec_output_conf vdec_capture_too_small vdec_start_capture; do fn vdec.c $f; done
} > "$W/code.h"
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wno-unused-function -fsanitize=address,undefined -fno-sanitize-recover=all \
	-I "$W" -o "$W/t" "$HERE/test.c"
"$W/t" "$@"
