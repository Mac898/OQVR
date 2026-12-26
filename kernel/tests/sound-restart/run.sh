#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC: takes the audio DSP client's command, response and prepare functions out of a kernel tree with the series
# applied, unchanged, and restarts a playing stream against a simulated DSP (test.c): a buffer handed back during the
# close, where the next start begins in the ring, and a close whose answer was lost. Exits non-zero on any failure.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
Q=${1:?usage: run.sh KSRC}/sound/soc/qcom/qdsp6
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
fn() { awk -v f="$2(" '!on && /^(static|int)/ && index($0, f) { on = 1 } on { print } on && /^}/ { exit }' "$Q/$1"; }
{
	grep -hE '^#define ASM_[A-Z0-9_]+[[:space:]]+0x[0-9A-Fa-f]+' "$Q/q6asm.c"
	grep -hE '^#define ASM_(CLIENT_EVENT|WRITE_TOKEN)_' "$Q/q6asm.h"
} > "$W/defs.h"
{
	fn q6asm.c q6asm_ac_send_cmd_sync
	fn q6asm.c q6asm_stream_callback
	fn q6asm.c q6asm_map_memory_regions
	fn q6asm-dai.c event_handler
	fn q6asm-dai.c q6asm_dai_prepare
} > "$W/code.h"
${CC:-cc} -std=gnu11 -O1 -g -Wall -fsanitize=address,undefined -fno-sanitize-recover=all -I "$W" -o "$W/t" "$HERE/test.c"
"$W/t"
