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
KIB=65532k	# the 64 MiB volume without its last block
MKFS="exec mke2fs -q -t ext4 -E nodiscard -L oqvr-vol $DEV $KIB"
MKFSF="exec mke2fs -q -F -t ext4 -E nodiscard -L oqvr-vol $DEV $KIB"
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
	rm -rf "$R/sys" "$R/proc" "$R/dev" "$R/usr" "$R/run"
	mkdir -p "$R/run" "$R/sys/kernel/quest2_handoff" "$R/sys/block/sda" "$R/proc/self" "$R/dev/mapper" \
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
clean_fs() { new_volume; "$E2/mke2fs" -q -t ext4 -L oqvr-vol "$BACK"; }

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
ok "  (and names the app's Delete and Create)" says "Delete, then Create"
rw -- format erase
ok "format erase refuses it too: nothing this program made" end_is 1
ok "  (no operation)" no_ops
rw -- status
ok "status calls it unknown data" says "holds unknown data"
reset_sys; new_volume
rm -r "$R/usr/libexec/oqvr-rwvol"
rw -- open "$MNT"
ok "open refuses without the image's e2fsprogs" end_is 1
ok "  (no operation)" no_ops

# --- a new volume with one byte that is not zero: another block of the storage than the volume's ---------------------
for at in $((1024 * 1024)) $((37 * 1024 * 1024 + 4095)) $((64 * 1024 * 1024 - 1)); do
	reset_sys; new_volume
	printf 'x' | dd of="$BACK" bs=1 seek=$at conv=notrunc 2> /dev/null
	sum=$(sha256sum < "$BACK")
	for verb in "open $MNT" "format erase"; do
		reset_sys
		rw -- $verb
		ok "$verb with a byte set at $at: refused" end_is 1
		ok "  (only the node made, nothing written)" ops_are "mknod $DEV 253:2"
		ok "  (names the block)" says "block $((at / 4096)) of the new volume (group $((at / 4096 / 510)))"
		ok "  (the volume is as it was)" [ "$(sha256sum < "$BACK")" = "$sum" ]
	done
done

# --- a new volume: mkfs, mount, close ----------------------------------------------------------------------------
reset_sys; new_volume
rw -- open "$MNT"
ok "open on a new (all-zero) volume: done" end_is 0
ok "  node, the format's mark, mke2fs (no discard) on the volume only, its end, then the mount" ops_are \
	"mknod $DEV 253:2" "flush $DEV" "flush $DEV" "$MKFS" "flush $DEV" "flush $DEV" "mount $DEV $MNT ext4 $FLAGS $OPTS"
ok "  the mark is gone from the volume" sh -c "! tail -c 4096 '$BACK' | grep -aq OQVR-FORMATTING"
ok "  e2fsck -fn passes" fs_ok
ok "  label oqvr-vol" fs_label_ok
ok "  every byte was read first" says "all 64 MiB of the new volume read as zeros"
rw -- close
ok "close: done" end_is 0
ok "  read-only, unmount, flush, then the devices users first (vol, crypt, linear), node gone" ops_are \
	"remount-ro $MNT" "syncfs $MNT" "umount $MNT" \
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
ok "  (that one command, between the mark and its end)" ops_are "mknod $DEV 253:2" "flush $DEV" "flush $DEV" \
	"$MKFSF" "flush $DEV" "flush $DEV"
ok "  a new filesystem (new UUID), clean" sh -c "[ '$(uuid)' != '$before' ]"
ok "  e2fsck -fn passes" fs_ok

# --- close when something holds on ---------------------------------------------------------------------------
reset_sys
mounted 43 "$W/a"
mounted 44 "$W/b"
rw OQVR_FAKE_BUSY="$W/b" -- close
ok "close with a busy mount: not done" end_is 1
ok "  read-only first, then unmounted newest first, flushed, no device removed" ops_are "remount-ro $W/b" \
	"syncfs $W/b" "umount $W/b" "umount $W/a" "mknod $DEV 253:2" "flush $DEV"
ok "  every volume device still there" sh -c "[ -e '$R/sys/block/dm-0' ] && [ -e '$R/sys/block/dm-2' ]"
ok "  the stop line says read-only, clean" says "busy: 1 mount(s) of $DEV left read-only (filesystem clean)"
# A file open for writing: no read-only remount, so the filesystem is frozen (journal out, clean) before the reset
reset_sys
mounted 43 "$W/a"
mounted 44 "$W/b"
rw OQVR_FAKE_BUSY="$W/b" OQVR_FAKE_RO_BUSY="$W/b" -- close
ok "close with a mount busy for writing: not done" end_is 1
ok "  read-only refused, so frozen once; the other mount unmounted; flushed; no device removed" ops_are \
	"remount-ro $W/b" "freeze $W/b" "syncfs $W/b" "umount $W/b" "umount $W/a" "mknod $DEV 253:2" "flush $DEV"
ok "  the stop line says frozen, clean" says "busy: 1 mount(s) of $DEV left frozen (filesystem clean)"
reset_sys
mounted 43 "$W/a"
mounted 44 "$W/b"
rw OQVR_FAKE_BUSY="$W/b" OQVR_FAKE_RO_BUSY="$W/b" OQVR_FAKE_FREEZE_FAIL=1 -- close
ok "close when neither read-only nor freeze works: not done, still flushed" end_is 1
ok "  (the free mount still unmounted)" ops_are "remount-ro $W/b" "freeze $W/b" "syncfs $W/b" "umount $W/b" "umount $W/a" \
	"mknod $DEV 253:2" "flush $DEV"
ok "  the stop line says writable" says "busy: 1 mount(s) of $DEV left writable; its devices stay"
# Every unmount works, yet another mount namespace holds the filesystem: made clean first, so that is a close
reset_sys
mounted 43 "$W/a"
rw OQVR_FAKE_DM_BUSY=qkx-vol -- close
ok "close with the filesystem held by another mount namespace: done" end_is 0
ok "  read-only before the unmount, flushed" sh -c "[ \"\$(head -n 5 '$W/ops')\" = \"\$(printf '%s\n' \
	'remount-ro $W/a' 'syncfs $W/a' 'umount $W/a' 'mknod $DEV 253:2' 'flush $DEV')\" ]"
ok "  says that it is clean" says "ok the filesystem is clean on the storage (read-only)"
ok "  and what stays" says "devices stay: still held, as by another mount namespace"
reset_sys
mounted 43 "$W/a"
rw OQVR_FAKE_DM_BUSY=qkx-vol OQVR_FAKE_RO_BUSY="$W/a" OQVR_FAKE_FREEZE_FAIL=1 -- close
ok "  neither read-only nor frozen: not done, and says why" end_is 1
ok "  (names the journal)" says "stop the filesystem may still be open and writable"
reset_sys; clean_fs
rw -- open "$MNT"
rw OQVR_FAKE_DM_BUSY=qkx-volc -- close
ok "close when the crypt device cannot go: done, the filesystem is clean" end_is 0
ok "  the node is kept" sh -c "[ -e '$R$DEV' ]"
reset_sys
rm -r "$R/sys/block/dm-2"
rw -- close
ok "close without a qkx-vol device: the rest removed, nothing unmounted or flushed" ops_are \
	"dm-remove qkx-volc" "dm-remove qkx-volt" "dm-remove qkx-volc-ro" "dm-remove qkx-volt-ro"

# --- how it was left is read from the storage -----------------------------------------------------------------------
sb() { "$E2/debugfs" -w -R "$1" "$BACK" > /dev/null 2>&1; }	# one change to the volume's filesystem
# Every step of the close ends well, yet the write that marks the filesystem clean never arrived
reset_sys; clean_fs; sb "feature needs_recovery"
mounted 43 "$W/a"
rw -- close
ok "close whose clean mark is not on the storage: not done, whatever the remount said" end_is 1
ok "  (says so)" says "stop not clean: not closed cleanly, its journal to replay (read-only)"
ok "  (the devices are still tidied away)" sh -c "[ ! -e '$R/sys/block/dm-2' ]"
reset_sys; clean_fs; sb "ssv state 3"
mounted 43 "$W/a"
rw OQVR_FAKE_RO_BUSY="$W/a" OQVR_FAKE_FREEZE_FAIL=1 -- close
ok "close of a filesystem that met errors (no remount, no freeze, unmounts well): not done" end_is 1
ok "  (says so)" says "stop not clean: errors recorded"
# A failed write of file data leaves the filesystem clean, so nothing but these two says that data was lost
reset_sys; clean_fs
rw -- open "$MNT"
rw OQVR_FAKE_SYNCFS_FAIL=1 OQVR_FAKE_DM_BUSY=qkx-vol -- close
ok "close after a failed write of file data: not done, though the filesystem is clean" end_is 1
ok "  (the last stop line, the one the return records, has the error)" sh -c \
	"grep 'OQVR_RWVOL stop' '$W/out' | tail -n 1 | grep -q 'file data may be lost: syncfs of $MNT: .*errno 5'"
rw OQVR_FAKE_DM_BUSY=qkx-vol -- close
ok "  a second close on the boot still says so (the kernel tells it only once)" sh -c \
	"grep -qx 'OQVR_RWVOL_END 1' '$W/out' && grep -q 'stop file data may be lost' '$W/out'"
reset_sys; clean_fs
rw -- open "$MNT"
mkdir -p "$R/sys/fs/ext4/dm-2"; echo 3 > "$R/sys/fs/ext4/dm-2/warning_count"
rw -- close
ok "close when a program's own syncfs took the error, but ext4 counted it: not done" sh -c \
	"grep -qx 'OQVR_RWVOL_END 1' '$W/out' && grep -q 'ext4 warnings since the mount: 3 (expected 0)' '$W/out'"
# A second close on the boot
reset_sys; clean_fs
rw -- open "$MNT"
rw OQVR_FAKE_DM_BUSY=qkx-vol -- close
rw OQVR_FAKE_DM_BUSY=qkx-vol -- close
ok "close after a close that left the devices held: done" end_is 0
ok "  (nothing remounted or unmounted)" sh -c "! grep -q -e remount -e '^umount' '$W/ops'"
reset_sys
mounted 43 "$W/a"
rw OQVR_FAKE_BUSY="$W/a" OQVR_FAKE_RO_BUSY="$W/a" OQVR_FAKE_FREEZE_BUSY=1 -- close
ok "close of a mount an earlier close froze: frozen and clean, not writable" says \
	"stop busy: 1 mount(s) of $DEV left frozen (filesystem clean)"
reset_sys; new_volume
rw -- close
ok "close of a volume that holds nothing yet: nothing to close" end_is 3
# A return while the set-up still runs: a warm reset then cuts mke2fs or e2fsck short, so nothing may say "closed"
for how in new old; do
	reset_sys; if [ $how = new ]; then new_volume; else clean_fs; fi
	rw OQVR_FAKE_E2_KILL=1 -- open "$MNT"
	rw -- close
	ok "close with the set-up of a volume ($how) not ended: not done, nothing touched" sh -c \
		"grep -qx 'OQVR_RWVOL_END 1' '$W/out' && grep -q 'stop its set-up had not ended' '$W/out' && [ ! -s '$W/ops' ]"
done
# A volume this boot never mounted is not this boot's to answer for; one it mounted is, also at the next close
reset_sys; clean_fs; sb "feature needs_recovery"
rw -- close
ok "close of an unclean volume this boot never mounted: nothing to close, not 'done'" end_is 3
ok "  (says how it is)" says "idle not mounted in this boot (its filesystem: not closed cleanly"
reset_sys; clean_fs
rw -- open "$MNT"
sb "feature needs_recovery"
rw -- close
ok "close of a mounted volume that stays unclean: not done" end_is 1
rw -- close
ok "  a second close, the devices gone: still not done" end_is 1
ok "  (says why)" says "the close that removed it did not leave the filesystem clean"
reset_sys; clean_fs
rw -- open "$MNT"
rw -- close
rw -- close
ok "a second close after a clean one: done" end_is 0
# What open finds
reset_sys; clean_fs
rw -- open "$MNT"
ok "open says how it was left: closed cleanly" says "info found closed cleanly"
reset_sys; sb "feature needs_recovery"
rw -- open "$MNT"
ok "open after no close: the journal replayed, mounted" end_is 0
ok "  (says how it was left)" says "info found not closed cleanly, its journal to replay"
reset_sys; sb "ssv state 3"
rw -- open "$MNT"
ok "open after recorded errors: checked in full, mounted" end_is 0
ok "  (says how it was left; e2fsck went over all of it)" sh -c "grep -q 'info found errors recorded' '$W/out' && grep -q 'check forced' '$W/out'"
reset_sys
rw OQVR_FAKE_E2FSCK_NOP=1 -- open "$MNT"
sb "feature needs_recovery"
reset_sys
rw OQVR_FAKE_E2FSCK_NOP=1 -- open "$MNT"
ok "open when the filesystem is not clean after e2fsck: refused, not mounted" end_is 1
ok "  (says so)" says "stop after e2fsck the filesystem is still not clean"
reset_sys; clean_fs
head -c 1024 /dev/urandom | dd of="$BACK" bs=1024 seek=1 conv=notrunc 2> /dev/null
rw -- open "$MNT"
ok "open with the superblock overwritten: refused, nothing changed" ops_are "mknod $DEV 253:2"
reset_sys; new_volume
rw -- open "$MNT"
dd if=/dev/zero of="$BACK" bs=1M count=1 conv=notrunc 2> /dev/null
reset_sys
rw -- open "$MNT"
ok "open with the filesystem's first MiB blank: refused, never taken for a new volume" ops_are "mknod $DEV 253:2"
ok "  (says why)" says "its start is blank, yet it was formatted: damaged, not new"
# An earlier release's filesystem has the last block too: whatever a file has there says nothing
reset_sys; clean_fs
printf 'OQVR-FORMATTING\0' | dd of="$BACK" bs=1 seek=$((65532 * 1024)) conv=notrunc 2> /dev/null
rw -- open "$MNT"
ok "open of a filesystem as large as the volume with the mark's bytes in its last block: kept" ops_are \
	"mknod $DEV 253:2" "exec e2fsck -p $DEV" "mount $DEV $MNT ext4 $FLAGS $OPTS"
# The first format cut short: before mke2fs wrote anything, and with its superblock on the storage already
for cut in empty headless early; do
	reset_sys; new_volume
	[ $cut = empty ] || "$E2/mke2fs" -q -F -t ext4 "$BACK" $KIB
	[ $cut != early ] || dd if=/dev/zero of="$BACK" bs=4096 seek=4 count=8000 conv=notrunc 2> /dev/null
	# mke2fs blanks the first block before it writes the superblock
	[ $cut != headless ] || dd if=/dev/zero of="$BACK" bs=4096 count=1 conv=notrunc 2> /dev/null
	printf 'OQVR-FORMATTING\0' | dd of="$BACK" bs=1 seek=$((65532 * 1024)) conv=notrunc 2> /dev/null
	rw -- open "$MNT"
	ok "open after a first format cut short ($cut): formatted again, mounted" end_is 0
	ok "  (mke2fs -F, no e2fsck)" ops_are "mknod $DEV 253:2" "flush $DEV" "flush $DEV" "$MKFSF" \
		"flush $DEV" "flush $DEV" \
		"mount $DEV $MNT ext4 $FLAGS $OPTS"
	ok "  (e2fsck -fn passes, the mark is gone)" sh -c \
		"'$E2/e2fsck' -fn '$BACK' > /dev/null 2>&1 && ! tail -c 4096 '$BACK' | grep -aq OQVR-FORMATTING"
done
reset_sys; new_volume
rw OQVR_FAKE_MKFS_FAIL=1 -- open "$MNT"
ok "open when mke2fs fails: refused" end_is 1
rw -- close
ok "  a close after it: not mounted in this boot" end_is 3
ok "  (the mark stays, so the next open formats again)" sh -c "tail -c 4096 '$BACK' | grep -aq OQVR-FORMATTING"

# --- stage 2's mount (system): the volume on its root, its home/ and var-lib/ bound -----------------------------
# The image's directories are a test root (OQVR_TEST_ROOT): its home and var/lib (read-only to the program: the
# fake's statvfs), the image's var/lib entries (a link into RAM, directories, a file), and the volume's root under run/
S=$W/sysroot
VR=$S/run/oqvr-vol
SYS="OQVR_TEST_ROOT=$S"
BIND=0x1000		# MS_BIND
reset_img() {
	rm -rf "$S"
	mkdir -p "$S/run" "$S/home" "$S/var/lib/dbus" "$S/var/lib/misc" "$S/var/lib/systemd"
	: > "$S/OQVR_TEST_ROOT"
	ln -s /run/bluetooth "$S/var/lib/bluetooth"
	echo image > "$S/var/lib/misc/seed"
	chmod 640 "$S/var/lib/misc/seed"
}
mode_is() { [ "$(stat -c %a "$1")" = "$2" ]; }
reset_sys; new_volume; reset_img
rm "$S/OQVR_TEST_ROOT"
rw $SYS -- system
ok "a test root without its marker file is refused before anything" sh -c "! grep -q OQVR_RWVOL_END '$W/out' && [ ! -s '$W/ops' ]"
reset_sys; new_volume; reset_img
rw $SYS -- system
ok "system on a new volume: done" end_is 0
ok "  mke2fs, the mount on the volume's root, then home/ and var-lib/ bound" ops_are "mknod $DEV 253:2" "flush $DEV" "flush $DEV" \
	"$MKFS" "flush $DEV" "flush $DEV" "mount $DEV $VR ext4 $FLAGS $OPTS" "bind $VR/home $S/home $BIND" "bind $VR/var-lib $S/var/lib $BIND"
ok "  layout 1 stamped; home/ and var-lib/ made 0755" sh -c "[ \"\$(cat '$VR/oqvr-layout')\" = 'oqvr-volume layout 1' ]"
ok "  (modes)" sh -c "[ \"\$(stat -c %a '$VR/home')\" = 755 ] && [ \"\$(stat -c %a '$VR/var-lib')\" = 755 ]"
ok "  the image's var/lib copied: its link into RAM, its directories, its file with its mode" sh -c \
	"[ \"\$(readlink '$VR/var-lib/bluetooth')\" = /run/bluetooth ] && [ -d '$VR/var-lib/dbus' ] && [ -d '$VR/var-lib/systemd' ] && [ \"\$(cat '$VR/var-lib/misc/seed')\" = image ]"
ok "  (the file's mode)" mode_is "$VR/var-lib/misc/seed" 640
ok "  the last ok line names both targets, the layout and that it is new" says \
	"ok system: home/ on /home, var-lib/ on /var/lib (layout 1, .* MiB free; new)"
rw $SYS -- status
ok "status lists the volume's root and both binds, and the layout" sh -c \
	"grep -q 'mounted on $VR\$' '$W/out' && grep -q 'mounted on $S/home\$' '$W/out' && grep -q 'mounted on $S/var/lib\$' '$W/out' && grep -q 'info layout 1\$' '$W/out'"
rw $SYS -- system
ok "system a second time on the boot: refused (mounted already)" end_is 1
ok "  (no operation)" no_ops
rw $SYS -- write-test
ok "write test on the mounted volume: done" end_is 0
ok "  16 MiB in 4096 blocks, read back, no earlier pattern" says "ok write-test wrote=16777216 blocks=4096 readback=.* mismatches=0 earlier=none"
ok "  the pattern kept on the volume's root, no device touched" sh -c \
	"[ \"\$(stat -c %s '$VR/write-test/pattern')\" = 16777216 ] && [ ! -e '$VR/write-test/pattern.new' ] && ! grep -v '^unlink $VR/write-test/pattern.new\$' '$W/ops' | grep -q ."
rw $SYS -- write-test
ok "a second write test reads the first one's pattern back first" says "earlier pattern reads back intact (4096 blocks"
ok "  and ends with earlier=intact" says "mismatches=0 earlier=intact"
sha_before=$(sha256sum "$VR/write-test/pattern")
printf 'X' | dd of="$VR/write-test/pattern" bs=1 seek=$((100 * 4096 + 77)) conv=notrunc 2> /dev/null
sha_bad=$(sha256sum "$VR/write-test/pattern")
rw $SYS -- write-test
ok "an earlier pattern that reads back different: stopped, nothing new written" end_is 1
ok "  (names the block)" says "block 100 of 4096 reads back different"
ok "  (the file left as it was)" sh -c "[ \"\$(sha256sum '$VR/write-test/pattern')\" = '$sha_bad' ] && [ '$sha_before' != '$sha_bad' ]"
rm -r "$VR/write-test"
rw $SYS -- close
ok "close after system: read-only, the binds, the volume's root, flush, devices" ops_are \
	"remount-ro $S/var/lib" "syncfs $S/var/lib" "umount $S/var/lib" \
	"umount $S/home" "umount $VR" "flush $DEV" "dm-remove qkx-vol" "dm-remove qkx-volc" "dm-remove qkx-volt" \
	"dm-remove qkx-volc-ro" "dm-remove qkx-volt-ro" "unlink $DEV"
# The next boot: what a program saved stays, what the image adds appears, nothing is formatted
echo saved > "$VR/var-lib/misc/seed"
KEPT="$VR/home"/kept.txt
echo mine > "$KEPT"
mkdir "$S/var/lib/new"
echo new > "$S/var/lib/new/f"
reset_sys
rw $SYS -- system
ok "system on the volume of an earlier boot: e2fsck -p, no mke2fs, the mounts" ops_are "mknod $DEV 253:2" \
	"exec e2fsck -p $DEV" "mount $DEV $VR ext4 $FLAGS $OPTS" "bind $VR/home $S/home $BIND" \
	"bind $VR/var-lib $S/var/lib $BIND"
ok "  the saved file and the home kept, the image's new entry added, no new stamp" sh -c \
	"[ \"\$(cat '$VR/var-lib/misc/seed')\" = saved ] && [ \"\$(cat '$KEPT')\" = mine ] && [ \"\$(cat '$VR/var-lib/new/f')\" = new ] && ! grep -q 'stamped' '$W/out'"
rw $SYS -- write-test
ok "write test: the volume's root is still the mount it needs" end_is 0
# A copy from the image cut short (power lost, a full volume) must not stay as the volume's own: a program would start
# from a broken or unreadable state file at every boot
mkdir "$S/var/lib/cut"
echo whole > "$S/var/lib/cut/state"
chmod 750 "$S/var/lib/cut"
chmod 644 "$S/var/lib/cut/state"
for cut in cut state; do
	reset_sys
	rw $SYS OQVR_FAKE_CUT=$cut -- system
	[ $cut = cut ] || : > "$VR/var-lib/cut/.oqvr-seed.new"		# and the file's data never arrived
	ok "system cut short before '$cut' is complete: nothing under its name" sh -c \
		"! grep -q OQVR_RWVOL_END '$W/out' && [ -z \"\$(find '$VR/var-lib' -name $cut)\" ]"
done
reset_sys
rw $SYS -- system
ok "  the next mount copies it whole, with the image's modes, and nothing is left over" sh -c \
	"[ \"\$(cat '$VR/var-lib/cut/state')\" = whole ] && [ \"\$(stat -c %a '$VR/var-lib/cut' '$VR/var-lib/cut/state' | tr '\n' ' ')\" = '750 644 ' ] && [ -z \"\$(find '$VR/var-lib' -name '.oqvr-seed*')\" ]"
# No room for one of them: the volume mounts without it, and the others and the next mount are as always
for full in cut state; do
	reset_sys
	rm -rf "$VR/var-lib/cut"
	rw $SYS OQVR_FAKE_FULL=$full -- system
	ok "system on a full volume, no room for '$full': mounted without it" end_is 0
	ok "  (nothing under its name, nothing left over)" sh -c \
		"[ -z \"\$(find '$VR/var-lib' -name $full -o -name '.oqvr-seed*')\" ] && [ -e '$VR/var-lib/misc/seed' ]"
done
# Refusals after the mount undo it
for t in "2:newer than this release's (1)" "x:is not a layout stamp"; do
	reset_sys
	echo "oqvr-volume layout ${t%%:*}" > "$VR/oqvr-layout"
	[ "${t%%:*}" = x ] && echo "something else" > "$VR/oqvr-layout"
	rw $SYS -- system
	ok "a stamp that $(echo "${t#*:}" | cut -c1-30): refused" end_is 1
	ok "  (mounted, then unmounted again; nothing bound)" ops_are "mknod $DEV 253:2" "exec e2fsck -p $DEV" \
		"mount $DEV $VR ext4 $FLAGS $OPTS" "syncfs $VR" "umount $VR"
	ok "  (says why)" says "${t#*:}"
done
echo "oqvr-volume layout 1" > "$VR/oqvr-layout"
mv "$VR/var-lib" "$VR/var-lib.real"
ln -s / "$VR/var-lib"
reset_sys
rw $SYS -- system
ok "the volume's var-lib as a link: refused, unmounted again" end_is 1
ok "  (nothing bound)" ops_are "mknod $DEV 253:2" "exec e2fsck -p $DEV" "mount $DEV $VR ext4 $FLAGS $OPTS" \
	"syncfs $VR" "umount $VR"
rm "$VR/var-lib"
mv "$VR/var-lib.real" "$VR/var-lib"
reset_sys
rw $SYS OQVR_FAKE_BIND_FAIL="$S/var/lib" -- system
ok "the second bind fails: refused, the first bind and the root unmounted, newest first" ops_are "mknod $DEV 253:2" \
	"exec e2fsck -p $DEV" "mount $DEV $VR ext4 $FLAGS $OPTS" "bind $VR/home $S/home $BIND" \
	"bind $VR/var-lib $S/var/lib $BIND" "syncfs $VR" "umount $S/home" "umount $VR"
reset_sys
rw $SYS OQVR_FAKE_RW="$S/var/lib" -- system
ok "var/lib writable already (its RAM copy came first): refused before the mount" end_is 1
ok "  (only the node made)" ops_are "mknod $DEV 253:2"
reset_sys
status "read-only: no UFS write allowlist (-95)"
rw $SYS -- system
ok "system when the handoff made the volume read-only: refused, nothing done" end_is 1
ok "  (no operation)" no_ops
reset_sys
rw $SYS -- write-test
ok "write test with the volume not mounted: refused" end_is 1
ok "  (only the node made: nothing written)" ops_are "mknod $DEV 253:2"
ok "  (says so)" says "not mounted on $VR"
reset_sys; new_volume; reset_img
head -c 4096 /dev/urandom > "$BACK"; truncate -s 64M "$BACK"
rw $SYS -- system
ok "system on a volume holding neither zeros nor ext4: refused, not formatted, not mounted" end_is 1
ok "  (only the node made)" ops_are "mknod $DEV 253:2"

# --- what the program may touch, over every run above --------------------------------------------------------
ok "only the volume's node, the mapper control and /dev/null are opened under /dev" sh -c \
	"! grep '^open ' '$W/all-ops' | grep -v -x -e 'open $DEV' -e 'open /dev/mapper/control' -e 'open /dev/null' | grep -q ."
ok "every node made is the volume's" sh -c "! grep '^mknod ' '$W/all-ops' | grep -v -q -x 'mknod $DEV 253:2'"
ok "every e2fsprogs run names the volume's node as its device" sh -c \
	"! grep '^exec ' '$W/all-ops' | grep -v -q ' $DEV\( [0-9]*k\)\?\$'"
ok "no device-mapper removal names the APK's device" sh -c "! grep -q '^dm-remove qkx-apk' '$W/all-ops'"
ok "every bind is the volume's home/ or var-lib/ onto its own target" sh -c \
	"! grep '^bind ' '$W/all-ops' | grep -v -x -e 'bind $VR/home $S/home $BIND' -e 'bind $VR/var-lib $S/var/lib $BIND' | grep -q ."
ok "every mount of a device is the volume's, on the test's mount point or the volume's root" sh -c \
	"! grep '^mount ' '$W/all-ops' | grep -v -x -e 'mount $DEV $MNT ext4 $FLAGS $OPTS' -e 'mount $DEV $VR ext4 $FLAGS $OPTS' | grep -q ."

echo "oqvr-rwvol host test: $([ $fails = 0 ] && echo PASS || echo FAIL) ($checks checks, $fails failed)"
[ $fails = 0 ]
