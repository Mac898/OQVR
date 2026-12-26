#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC: takes the functions below out of drivers/bluetooth of a kernel tree with the series applied, unchanged,
# builds them against the stand-ins in main.c and runs its cases under ASan and UBSan: which packets and commands reach
# the controller, the answer to the others, what a failing or stalled controller leads to.
# Prints one line per case and a summary; exits non-zero on any failure.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
KSRC=${1:?usage: run.sh KSRC}
SRC=$(cd "$KSRC" && pwd)/drivers/bluetooth
[ -f "$SRC/hci_qca.c" ] || { echo "run.sh: no $SRC/hci_qca.c"; exit 1; }
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
grep -E '^#define QCA_(OP_|STATUS_|RESTART|SSR_DUMP_HANDLE)' "$SRC/hci_qca.c" > "$W/qca.inc"
# take FILE FUNCTION...
take() {
	src=$SRC/$1
	shift
	for f in "$@"; do
		awk -v f="$f" '!on && $0 ~ "^(static|struct) .*[ *]" f "\\(" { on = 1; b = "" }
			on { b = b $0 "\n" }
			on && /^[^{]*;$/ && b !~ /\{/ { on = 0 }
			on && /^}/ { printf "%s\n", b; n++; exit }
			END { exit !n }' "$src" >> "$W/qca.inc" ||
			{ echo "run.sh: $src has no $f (a tree with the series applied?)"; exit 1; }
	done
}
take hci_h4.c h4_recv_buf
take btqca.c qca_request_firmware
take hci_qca.c qca_frame_valid qca_cmd_allowed qca_refuse qca_enqueue qca_dump_wanted qca_restart \
	qca_restart_window_open qca_count_restart qca_hw_error qca_reset qca_recv_event qca_set_baudrate qca_port_open \
	qca_port_close qca_flush qca_ibs_reset qca_power_shutdown qca_power_off qca_setup
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wno-unused-function -Wno-unused-but-set-variable -fsanitize=address,undefined -fno-sanitize-recover=all \
	-I "$W" -o "$W/bt-qca-test" "$HERE/main.c"
"$W/bt-qca-test"
