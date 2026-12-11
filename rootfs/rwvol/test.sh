#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# test.sh: host test of oqvr-rwvol's order of operations and refusals. Builds oqvr-rwvol.c with the host compiler and
# runs it under test-fake.so (LD_PRELOAD): sysfs, the handoff's status, the mount table, the mapper nodes and the
# device-mapper control are files in a temporary root, mount/umount/DM_DEV_REMOVE are recorded, and the volume is a
# 64 MiB loop file in that root that the host's mke2fs and e2fsck really format and check. No root, no block device,
# no mount, nothing outside the work directory is changed.
#
#   rwvol/test.sh [WORKDIR]     WORKDIR default: a new directory from mktemp -d (removed at the end)
#   CC (default cc), E2 (the directory with the host's mke2fs and e2fsck, default /usr/sbin)
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-cc}
E2=${E2:-/usr/sbin}
for t in mke2fs e2fsck debugfs dumpe2fs; do
	[ -x "$E2/$t" ] || { echo "rwvol test: no $E2/$t (e2fsprogs)"; exit 1; }
done
if [ -n "${1:-}" ]; then W=$1; mkdir -p "$W"; KEEP=1; else W=$(mktemp -d); KEEP=; fi
W=$(cd "$W" && pwd)
trap '[ -n "$KEEP" ] || rm -rf "$W"' EXIT
$CC -O2 -Wall -Wextra -Werror -U_FORTIFY_SOURCE -o "$W/oqvr-rwvol" "$HERE/oqvr-rwvol.c"
$CC -O2 -Wall -Wextra -Werror -U_FORTIFY_SOURCE -shared -fPIC -o "$W/fake.so" "$HERE/test-fake.c" -ldl
"$W/oqvr-rwvol" --selftest

R=$W/root
BACK=$R/backing/253_2
DEV=/dev/mapper/qkx-vol
MNT=$W/mnt
OPTS=nodiscard,barrier=1,data=ordered,errors=remount-ro
MKFS="exec mke2fs -q -t ext4 -E nodiscard -L oqvr-vol $DEV"
FLAGS=0x406		# MS_NOATIME | MS_NODEV | MS_NOSUID
mkdir -p "$MNT" "$W/a" "$W/b"
: > "$W/all-ops"
fails=0
checks=0

ok() {	# ok WHAT COND...: one check
	what=$1; shift
	checks=$((checks + 1))
	if "$@"; then
		printf '%-72s ok\n' "$what"
	else
		printf '%-72s FAIL\n' "$what"; fails=$((fails + 1))
		sed 's/^/    out: /' "$W/out"; sed 's/^/    ops: /' "$W/ops"
	fi
}

dm() {	# dm SYSNAME NAME MAJ:MIN [RO]
	mkdir -p "$R/sys/block/$1/dm"
	echo "$2" > "$R/sys/block/$1/dm/name"
	echo "$3" > "$R/sys/block/$1/dev"
	echo "${4:-0}" > "$R/sys/block/$1/ro"
}

status() { printf 'state done; keys wiped\nvolume %s\n' "$1" > "$R/sys/kernel/quest2_handoff/status"; }

# The system as the handoff leaves it on a read-write boot: the volume's stack, the read-only check devices, the
# APK's device (never the volume's) and a disk; nothing mounted, no mapper node yet
reset_sys() {
	rm -rf "$R/sys" "$R/proc" "$R/dev" "$R/usr"
	mkdir -p "$R/sys/kernel/quest2_handoff" "$R/sys/block/sda" "$R/proc/self" "$R/dev/mapper" \
		"$R/usr/libexec/oqvr-rwvol"
	status "read-write qkx-vol, 32 groups"
	dm dm-0 qkx-volt 253:0
	dm dm-1 qkx-volc 253:1
	dm dm-2 qkx-vol 253:2
	dm dm-3 qkx-volt-ro 253:3 1
	dm dm-4 qkx-volc-ro 253:4 1
	dm dm-5 qkx-apk0 253:5 1
	echo 8:0 > "$R/sys/block/sda/dev"
	: > "$R/proc/self/mountinfo"
	: > "$R/dev/mapper/control"
	for t in mke2fs e2fsck; do : > "$R/usr/libexec/oqvr-rwvol/$t"; chmod 700 "$R/usr/libexec/oqvr-rwvol/$t"; done
}

new_volume() { mkdir -p "$R/backing"; rm -f "$BACK"; truncate -s 64M "$BACK"; }

mounted() { echo "$1 1 253:2 / $2 rw,noatime - ext4 $DEV rw" >> "$R/proc/self/mountinfo"; }

# rw [VAR=VALUE...] -- ARGS...: oqvr-rwvol ARGS under the fake; output in out, the recorded operations (opens left
# out) in ops, every record also in all-ops
rw() {
	e=
	while [ "$1" != -- ]; do e="$e $1"; shift; done
	shift
	: > "$W/ops.raw"
	# shellcheck disable=SC2086
	env LD_PRELOAD="$W/fake.so" OQVR_FAKE_ROOT="$R" OQVR_FAKE_LOG="$W/ops.raw" OQVR_FAKE_E2="$E2" $e \
		"$W/oqvr-rwvol" "$@" > "$W/out" 2>&1 || true
	cat "$W/ops.raw" >> "$W/all-ops"
	grep -v '^open ' "$W/ops.raw" > "$W/ops" || true
}

end_is() { grep -qx "OQVR_RWVOL_END $1" "$W/out"; }
ops_are() { printf '%s\n' "$@" | diff -q - "$W/ops" > /dev/null; }
no_ops() { [ ! -s "$W/ops" ]; }
says() { grep -q -- "$1" "$W/out"; }
fs_ok() { "$E2/e2fsck" -fn "$BACK" > /dev/null 2>&1; }
fs_has() { "$E2/debugfs" -R "ls -l /" "$BACK" 2>/dev/null | grep -q " $1\$"; }
uuid() { "$E2/dumpe2fs" -h "$BACK" 2>/dev/null | sed -n 's/^Filesystem UUID: *//p'; }
fs_label_ok() { "$E2/dumpe2fs" -h "$BACK" 2>/dev/null | grep -q '^Filesystem volume name: *oqvr-vol$'; }
dm_there() { [ -e "$R/sys/block/$1" ]; }

# --- refusals before anything is touched -----------------------------------------------------------------------
reset_sys; new_volume
rw OQVR_FAKE_UID=1000 -- open "$MNT"
ok "open refuses without root, touches nothing" end_is 1
ok "  (no operation)" no_ops
rw -- open mnt
ok "open refuses a relative mount point" end_is 1
ok "  (no operation)" no_ops
status "read-only: no UFS write allowlist (-95)"
rw -- open "$MNT"
ok "open refuses when the handoff made the volume read-only" end_is 1
ok "  (no node made, no mkfs, no mount)" no_ops
status "refused: allowlist set, qkx-vol (-12)"
rw -- open "$MNT"
ok "open refuses a status that only names qkx-vol" end_is 1
ok "  (no operation)" no_ops
rm "$R/sys/kernel/quest2_handoff/status"
rw -- open "$MNT"
ok "open refuses without the handoff's status" end_is 1
reset_sys
rm -r "$R/sys/block/dm-2"
rw -- open "$MNT"
ok "open refuses when there is no qkx-vol device" end_is 1
ok "  (no operation)" no_ops
reset_sys
echo 1 > "$R/sys/block/dm-2/ro"
rw -- open "$MNT"
ok "open refuses a read-only qkx-vol device" end_is 1
ok "  (no operation)" no_ops
reset_sys
: > "$R$DEV"; echo 8:5 > "$R$DEV.rdev"
rw -- open "$MNT"
ok "open refuses a node with another device's numbers" end_is 1
ok "  (no operation; the node is left as it was)" sh -c "[ ! -s '$W/ops' ] && [ \"\$(cat '$R$DEV.rdev')\" = 8:5 ]"
reset_sys
: > "$R$DEV"
rw -- open "$MNT"
ok "open refuses a node that is not a block device" end_is 1
reset_sys
mounted 40 "$W/a"
rw -- open "$MNT"
ok "open refuses a volume that is mounted already" end_is 1
ok "  (only the node made: no mkfs, no fsck, no mount)" ops_are "mknod $DEV 253:2"
reset_sys
head -c 4096 /dev/urandom > "$BACK"; truncate -s 64M "$BACK"
rw -- open "$MNT"
ok "open refuses a volume that holds neither zeros nor ext4" end_is 1
ok "  (no mkfs, no mount)" ops_are "mknod $DEV 253:2"
ok "  (and names format erase)" says "format erase"
rw -- status
ok "status calls it unknown data" says "holds unknown data"
reset_sys; new_volume
rm -r "$R/usr/libexec/oqvr-rwvol"
rw -- open "$MNT"
ok "open refuses without the image's e2fsprogs" end_is 1
ok "  (no operation)" no_ops

# --- a new volume: mkfs, mount, close ----------------------------------------------------------------------------
reset_sys; new_volume
rw -- open "$MNT"
ok "open on a new (all-zero) volume: done" end_is 0
ok "  node, then mke2fs (no discard) on the volume only, then the mount" ops_are "mknod $DEV 253:2" "$MKFS" \
	"mount $DEV $MNT ext4 $FLAGS $OPTS"
ok "  e2fsck -fn passes" fs_ok
ok "  label oqvr-vol" fs_label_ok
rw -- close
ok "close: done" end_is 0
ok "  unmount, flush, then the devices users first (vol, crypt, linear), node gone" ops_are "umount $MNT" \
	"flush $DEV" "dm-remove qkx-vol" "dm-remove qkx-volc" "dm-remove qkx-volt" "dm-remove qkx-volc-ro" \
	"dm-remove qkx-volt-ro" "unlink $DEV"
ok "  the APK's device and the disk are left alone" sh -c "[ -e '$R/sys/block/dm-5' ] && [ -e '$R/sys/block/sda' ]"

# --- an existing filesystem: checked, never formatted -----------------------------------------------------------
reset_sys
echo kept > "$W/keep.src"
"$E2/debugfs" -w -R "write $W/keep.src keep" "$BACK" > /dev/null 2>&1
rw -- open "$MNT"
ok "open on an ext4 volume: done" end_is 0
ok "  e2fsck -p, no mke2fs, then the mount" ops_are "mknod $DEV 253:2" "exec e2fsck -p $DEV" \
	"mount $DEV $MNT ext4 $FLAGS $OPTS"
ok "  the file written before is still there" fs_has keep

# --- a damaged filesystem: open refuses, repair fixes -----------------------------------------------------------
reset_sys
printf 'clri <2>\nssv state 0\n' > "$W/damage"
"$E2/debugfs" -w -f "$W/damage" "$BACK" > /dev/null 2>&1
rw -- open "$MNT"
ok "open refuses an ext4 that e2fsck -p cannot fix" end_is 1
ok "  (e2fsck -p only; no mount)" ops_are "mknod $DEV 253:2" "exec e2fsck -p $DEV"
ok "  (and names repair)" says "oqvr-rwvol repair"
mounted 41 "$W/a"
rw -- repair
ok "repair refuses a mounted volume" end_is 1
ok "  (no operation)" no_ops
reset_sys
rw -- repair
ok "repair: e2fsck -f -y on the volume" end_is 0
ok "  (that one command)" ops_are "mknod $DEV 253:2" "exec e2fsck -f -y $DEV"
ok "  e2fsck -fn passes after it" fs_ok

# --- format erase ---------------------------------------------------------------------------------------------
before=$(uuid)
reset_sys
mounted 42 "$W/a"
rw -- format erase
ok "format erase refuses a mounted volume" end_is 1
ok "  (only the node made)" ops_are "mknod $DEV 253:2"
rw -- format
ok "format without erase is not a verb" sh -c "! grep -q OQVR_RWVOL_END '$W/out' && [ ! -s '$W/ops' ]"
reset_sys
rw -- format erase
ok "format erase: mke2fs -F on the unmounted volume" end_is 0
ok "  (that one command)" ops_are "mknod $DEV 253:2" "exec mke2fs -q -F -t ext4 -E nodiscard -L oqvr-vol $DEV"
ok "  a new filesystem (new UUID), clean" sh -c "[ '$(uuid)' != '$before' ]"
ok "  e2fsck -fn passes" fs_ok

# --- close when something holds on ---------------------------------------------------------------------------
reset_sys
mounted 43 "$W/a"
mounted 44 "$W/b"
rw OQVR_FAKE_BUSY="$W/b" -- close
ok "close with a busy mount: not done" end_is 1
ok "  newest first, the busy one remounted read-only, flushed, no device removed" ops_are "umount $W/b" \
	"remount-ro $W/b" "umount $W/a" "mknod $DEV 253:2" "flush $DEV"
ok "  every volume device still there" sh -c "[ -e '$R/sys/block/dm-0' ] && [ -e '$R/sys/block/dm-2' ]"
reset_sys
rw OQVR_FAKE_DM_BUSY=qkx-volc -- close
ok "close when the crypt device cannot go: not done" end_is 1
ok "  the node is kept" sh -c "[ -e '$R$DEV' ]"
reset_sys
rm -r "$R/sys/block/dm-2"
rw -- close
ok "close without a qkx-vol device: the rest removed, nothing unmounted or flushed" ops_are \
	"dm-remove qkx-volc" "dm-remove qkx-volt" "dm-remove qkx-volc-ro" "dm-remove qkx-volt-ro"

# --- what the program may touch, over every run above --------------------------------------------------------
ok "only the volume's node, the mapper control and /dev/null are opened under /dev" sh -c \
	"! grep '^open ' '$W/all-ops' | grep -v -x -e 'open $DEV' -e 'open /dev/mapper/control' -e 'open /dev/null' | grep -q ."
ok "every node made is the volume's" sh -c "! grep '^mknod ' '$W/all-ops' | grep -v -q -x 'mknod $DEV 253:2'"
ok "every e2fsprogs run names the volume's node as its device" sh -c \
	"! grep '^exec ' '$W/all-ops' | grep -v -q ' $DEV\$'"
ok "no device-mapper removal names the APK's device" sh -c "! grep -q '^dm-remove qkx-apk' '$W/all-ops'"

echo "oqvr-rwvol host test: $([ $fails = 0 ] && echo PASS || echo FAIL) ($checks checks, $fails failed)"
[ $fails = 0 ]
