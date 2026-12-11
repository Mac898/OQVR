#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# userfiles.sh: copies this headset's own firmware and per-unit calibration (the files collect.sh lists, read through
# Android's own mounts) into the app's private storage, where the app packs them for Linux (UserFiles.java). The app
# runs it through Magisk's su at each launch:
#
#   su -c "sh <files>/bin/userfiles.sh copy <files>/collect UID"
#
# What it reads: the firmware and calibration files of collect.sh's fixed lists and the Bluetooth firmware it found
# (it runs `collect.sh scan` beside it and takes the paths that scan printed, only under /vendor and /persist) and at
# most ONLINE_MAX files of /persist/calibration/online. Never /persist/secnvm, /persist/certificates or a block device.
# What it writes: only <files>/collect of this app (DEST must be the app's own files directory's collect/; built as
# collect.new, then renamed), owned by the app's uid (UID, which must own the files directory), 0700/0600, labelled as
# the files directory. Never a partition, /vendor, /persist, /system or Magisk's files.
# Bounded: at most MAX_BYTES in all (the loader's limit for the file it becomes), FILE_MAX per calibration file.
#
# Output: `OQVR_USERFILES copied FW UNIT ONLINE BYTES`, `OQVR_USERFILES skip NAME WHY` per file left out, and last
# `OQVR_USERFILES_END RC`. File contents are never printed.
#
# Test mode: with OQVR_TEST_ROOT (a directory holding the file OQVR_TEST_ROOT) every device path is under it.
umask 077
PKG=org.openquestvr.userspace
MAX_BYTES=67108864
FILE_MAX=1048576
ONLINE_MAX=32
R=
if [ -n "${OQVR_TEST_ROOT:-}" ]; then
	case $OQVR_TEST_ROOT in /?*) ;; *) echo "userfiles.sh: bad OQVR_TEST_ROOT" >&2; exit 2 ;; esac
	[ -f "$OQVR_TEST_ROOT/OQVR_TEST_ROOT" ] || { echo "userfiles.sh: OQVR_TEST_ROOT has no marker file" >&2; exit 2; }
	R=$OQVR_TEST_ROOT
fi
end() { echo "OQVR_USERFILES_END $1"; exit "$1"; }
stop() { echo "OQVR_USERFILES stop $1"; end 1; }

[ "$(id -u 2>/dev/null)" = 0 ] || end 1
[ "${1:-}" = copy ] || { echo "usage: userfiles.sh copy DEST UID" >&2; exit 2; }
DEST=${2:-}
OWNER=${3:-}
case $DEST in
"/data/user/0/$PKG/files/collect" | "/data/data/$PKG/files/collect") ;;
*) stop "DEST is not this app's files/collect" ;;
esac
case $OWNER in '' | *[!0-9]*) stop "UID is not a number" ;; esac
FILES=$R${DEST%/collect}
[ "$(stat -c %u "$FILES" 2>/dev/null)" = "$OWNER" ] || stop "UID does not own the app's files directory"
D=$R$DEST

here=${0%/*}
SCAN=$(sh "$here/collect.sh" scan 2>/dev/null)
echo "$SCAN" | grep -qx 'OQVR_COLLECT_END 0' || stop "collect.sh scan did not finish"

# writes: the app's own files/collect.new (then renamed over files/collect)
rm -rf "$D.new"
mkdir -p "$D.new/firmware" "$D.new/persist" || stop "cannot make $DEST.new"
total=0 nfw=0 nunit=0 non=0

# copy_one SRC DST [SHA]: one file (SRC an absolute device path, DST under collect.new) if it fits the limits.
copy_one() {
	case $2 in *..* | /* | *[!A-Za-z0-9._/-]*) echo "OQVR_USERFILES skip $2 name"; return 1 ;; esac
	sz=$(stat -c %s "$R$1" 2>/dev/null)
	case $sz in '' | *[!0-9]*) echo "OQVR_USERFILES skip $2 unreadable"; return 1 ;; esac
	if [ $((total + sz)) -gt $MAX_BYTES ]; then
		echo "OQVR_USERFILES skip $2 over the total limit"
		return 1
	fi
	mkdir -p "$D.new/${2%/*}" && cp "$R$1" "$D.new/$2" || { echo "OQVR_USERFILES skip $2 copy failed"; return 1; }
	if [ -n "${3:-}" ]; then
		got=$(sha256sum "$D.new/$2" 2>/dev/null)
		[ "${got%% *}" = "$3" ] || { rm -f "$D.new/$2"; echo "OQVR_USERFILES skip $2 changed while copied"; return 1; }
	fi
	total=$((total + sz))
	return 0
}

while read -r tag kind name size sha path; do
	[ "$tag" = OQVR_COLLECT ] || continue
	case $kind in
	fw | bt)
		case $path in /vendor/*) ;; *) echo "OQVR_USERFILES skip firmware/$name path"; continue ;; esac
		copy_one "$path" "firmware/$name" "$sha" && nfw=$((nfw + 1))
		;;
	unit)
		[ "${size:-0}" -le $FILE_MAX ] 2>/dev/null || { echo "OQVR_USERFILES skip persist/$name size"; continue; }
		copy_one "/persist/$name" "persist/$name" && nunit=$((nunit + 1))
		;;
	esac
done <<EOF
$SCAN
EOF

for f in "$R"/persist/calibration/online/*; do
	[ -f "$f" ] || continue
	[ "$non" -lt $ONLINE_MAX ] || { echo "OQVR_USERFILES skip persist/calibration/online/ more than $ONLINE_MAX files"; break; }
	b=${f##*/}
	sz=$(stat -c %s "$f" 2>/dev/null)
	[ "${sz:-0}" -le $FILE_MAX ] 2>/dev/null || { echo "OQVR_USERFILES skip persist/calibration/online/$b size"; continue; }
	copy_one "/persist/calibration/online/$b" "persist/calibration/online/$b" && non=$((non + 1))
done

# writes: collect.new renamed over collect, given to the app (owner, modes, the files directory's SELinux label)
rm -rf "$D" && mv "$D.new" "$D" || stop "cannot replace $DEST"
chown -R "$OWNER:$OWNER" "$D" && chmod -R u=rwX,go= "$D" || stop "cannot give $DEST to the app"
ctx=$(stat -c %C "$FILES" 2>/dev/null)
if [ -n "$ctx" ] && [ "$ctx" != "?" ]; then
	chcon -R "$ctx" "$D" 2>/dev/null || echo "OQVR_USERFILES warn label: chcon failed"
fi
echo "OQVR_USERFILES copied $nfw $nunit $non $total"
end 0
