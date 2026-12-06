#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Ensure a target DTB reserves the two userspace-handoff regions as no-map
# /reserved-memory nodes (module/qkx_handoff.h), adding them if absent and
# refusing if a node of that name exists with a different reg or without
# no-map. Edits <dtb> in place; run it on a temporary copy.
# Usage: handoff-dtb.sh <dtb>
set -euo pipefail
DTB=${1:?usage: handoff-dtb.sh <dtb>}
die() { echo "handoff-dtb: $*" >&2; exit 1; }
RM=/reserved-memory
[ "$(fdtget -t x "$DTB" $RM '#address-cells')" = 2 ] &&
	[ "$(fdtget -t x "$DTB" $RM '#size-cells')" = 2 ] ||
	die "$RM must use 2 address and 2 size cells"
ensure() { # name base size compatible
	local node=$RM/$1 reg
	if fdtget "$DTB" "$node" reg >/dev/null 2>&1; then
		reg=$(fdtget -t x "$DTB" "$node" reg)
		[ "$reg" = "$2" ] || die "$node reg is '$reg', expected '$2'"
		fdtget -p "$DTB" "$node" | grep -qx no-map || die "$node lacks no-map"
	else
		fdtput -c "$DTB" "$node"
		fdtput -t x "$DTB" "$node" reg $2
		fdtput -t s "$DTB" "$node" compatible "$3"
		fdtput -t s "$DTB" "$node" no-map ""
	fi
}
# reg cells as fdtget -t x prints them: hi lo size-hi size-lo
ensure qkx-keys@933ff000 "0 933ff000 0 1000" qkx,key-handoff
ensure qkx-meta@92f00000 "0 92f00000 0 100000" qkx,handoff-meta
SIZE=$(stat -c %s "$DTB")
[ "$SIZE" -le $((2 * 1024 * 1024 - 4096)) ] || die "DTB is $SIZE bytes; handoff limit is 2 MiB - 4 KiB"
echo "handoff-dtb: key page and metadata reservations present" >&2
