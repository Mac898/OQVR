#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# launch.sh: the root half of the app's Launch. The app (MainActivity, Launcher) runs it through Magisk's su:
#
#   su -c "sh <files>/bin/launch.sh check   <work>"    read-only checks (and the loader map); changes nothing
#   su -c "sh <files>/bin/launch.sh prepare <work>"    the checks again, the loader's self-check, Android Wi-Fi off,
#                                                      the quiesce, the boot files copied out of the installed APK,
#                                                      the secure ION ranges
#   su -c "sh <files>/bin/launch.sh jump    <work>"    the app-made files staged, the loader's self-check once more,
#                                                      the display off, the loader
#   su -c "sh <files>/bin/launch.sh cleanup [wifi-on]"  the staged files removed, the wake lock dropped, Android Wi-Fi
#                                                      turned back on if asked (after a launch that did not happen,
#                                                      and after the return to Android)
#
# <work> is the app's own directory for one launch. The app writes <work>/plan:
#   apk PATH                  the installed base.apk the app runs from (must equal `pm path`)
#   entries OFF LEN           assets/oqvr/boot/entries.txt in that APK (the boot files' lengths and sha256)
#   file ASSET OFF            each boot file's offset in the APK (its length and sha256 come from entries.txt),
#                             including the loader map oqvr/boot/loaders.txt and every loader it names
#   wifi_off 1|0              turn Android Wi-Fi off before the launch (the app's option)
#   volume 1|0                give Linux the app's read-write volume (oqvr-volume.bin) if there is one; the loader maps
#                             it last and checks it again, and a failing volume check only leaves it out of the jump
# and, before `jump`, the files it made from them: boot.dtb (the APK's DTB with the secure ranges reserved),
# user.gz (the user's settings, a gzip'd cpio padded to the slot entries.txt names), manifest.json (the
# userdata handoff's manifest) and, if the user's firmware and calibration go along, user-files.cpio (the loader's
# extra file), each listed in the plan as `made NAME LEN SHA256`. Before `check` it writes reserved.txt: the APK's
# device tree's fixed reserved-memory regions, which check and prepare compare with the running Android's (a
# difference is a warning, never a stop).
#
# Every line it prints for the app: `OQVR_LAUNCH ok|warn|stop|info STEP TEXT`, `OQVR_FACT KEY VALUE`,
# `OQVR_IONSEC START-END`, and last `OQVR_LAUNCH_END RC`. A stop ends the verb with RC 1 before anything is armed;
# after `prepare` has changed something, a stop also undoes what it can (cleanup) and says what stays.
#
# What it writes: root's own staging directory /data/local/tmp/qkx-stage (0700: every file is copied, checked and
# loaded there, named relative to it, so no one else can plant a link or swap a file between a check and its use);
# the loader's input files directly under /data/local/tmp (the only place the loader opens them, by name: each moved
# there from the staging directory in one rename and checked again right before the loader; root, 0600, removed by
# cleanup); Android's Wi-Fi setting (off, and back on by cleanup when it was on); runtime state that a restart of
# Android resets (stopped services, a wake lock, the VR power manager's automation, the display asleep, loaded
# modules). Never a partition, /system, /vendor, /persist or Magisk's files. The Wi-Fi credential and the password
# hash in user.gz are never printed.
#
# /data/local/tmp belongs to Android's shell user (0771), so that user can rename or replace any name in it; the
# loader takes its inputs only from there. What stays: the time between the last check of those names and the
# loader opening them (no wait in between). The extra file is also bound to its inode (extra_ino), the APK to its
# own (apk_ino); the kernel, initramfs, device tree and manifest are bound by that last check only.
#
# The loader: the APK carries one kexec loader build per Android kernel group, with that group's two helper modules
# (ion_secmap.ko, marker_read.ko), and a map (oqvr/boot/loaders.txt) from `uname -r` patterns (and optionally the
# sha256 of /proc/version) to them. The script takes the map's matching loaders in order and runs each in its
# self-check mode (selfcheck_only=1: the loader checks its parameters and this kernel, then returns an error with
# nothing opened, staged or changed; it never stays loaded); the first that passes is the one used, with its group's
# helpers. No matching loader, or none that passes, is a stop before anything changes.
#
# Android's shell is mksh: its arithmetic is 32-bit, so every address and large number is compared in awk.
# Test mode: with OQVR_TEST_ROOT (a directory holding the file OQVR_TEST_ROOT) every device path is under it.
umask 077
PKG=org.openquestvr.userspace
T=/data/local/tmp
MIN_LEVEL=40                 # battery percent: the launch needs at least this much (Linux charges at most 0.5 A)
MAX_TEMP=420                 # battery temperature in 0.1 C: no launch above 42.0 C
WIN_LO=90000000              # the loader's window (Image, metadata, initramfs, DTB, key page): plain System RAM
WIN_HI=93400000
DTB_MAX=2093056              # the loader's DTB limit with the handoff: 2 MiB - 4 KiB
MANIFEST_MAX=65536
EXTRA_MAX=67108864           # the loader's limit for its extra file (the user's files)
RM=/sys/firmware/devicetree/base/reserved-memory
LOADER_MAP=oqvr/boot/loaders.txt
MAX_CANDIDATES=4             # the most loaders tried on one kernel
SD_NAME=qkx-stage            # root's staging directory under /data/local/tmp
# The loader's inputs under /data/local/tmp (published from the staging directory), the files only ever kept in the
# staging directory, and the names earlier versions of this script staged directly under /data/local/tmp.
PUBLISHED="qkx-Image qkx-initramfs qkx-boot.dtb qkx-manifest.json qkx-user.cpio"
STAGE_FILES="$PUBLISHED qkx.ko qkx-probe.ko qkx_marker.ko ion_secmap.ko qkx-params.txt qkx-initramfs.base qkx-user.gz qkx-volume-tool"
LEGACY="qkx.ko qkx-probe.ko qkx_marker.ko ion_secmap.ko qkx-initramfs.base qkx-params.tmp qkx-user.tmp"
UNSUPPORTED="this Quest OS build is not supported yet: report it (on Discord, with the app's report) so a loader can be added"

R=
if [ -n "${OQVR_TEST_ROOT:-}" ]; then
	case $OQVR_TEST_ROOT in /?*) ;; *) echo "launch.sh: bad OQVR_TEST_ROOT" >&2; exit 2 ;; esac
	[ -f "$OQVR_TEST_ROOT/OQVR_TEST_ROOT" ] || { echo "launch.sh: OQVR_TEST_ROOT has no marker file" >&2; exit 2; }
	R=$OQVR_TEST_ROOT
fi
TT=$R$T
STAGE_DIR=$TT/$SD_NAME
OWNER=0                      # the staging directory's and the staged files' owner (test mode: the test's user)
[ -n "$R" ] && OWNER=${OQVR_TEST_OWNER:-0}

say() { echo "OQVR_LAUNCH $1 $2 $3"; }
fact() { echo "OQVR_FACT $1 $2"; }
CHANGED=
IN_STAGE=
AUTOMATION_OFF=
DISPLAY_SLEPT=
WIFI_WAS_ON=0
nogo() {
	say stop "$1" "$2"
	if [ -n "$CHANGED" ]; then
		undo
		say info undo "staged files removed, wake lock dropped; services stopped for the launch (tracking, cameras) stay stopped until Android restarts"
	elif [ -n "$IN_STAGE" ]; then
		remove_staged
	fi
	echo "OQVR_LAUNCH_END 1"
	exit 1
}

# --- reading the plan and the APK ------------------------------------------------------------------------------
plan_get() { sed -n "s/^$1 //p" "$WORK/plan" | head -n 1; }
read_plan() {
	[ -f "$WORK/plan" ] || nogo plan "no plan in $WORK"
	PLAN_APK=$(plan_get apk)
	set -- $(plan_get entries)
	ENT_OFF=${1:-} ENT_LEN=${2:-}
	case $ENT_OFF$ENT_LEN in '' | *[!0-9]*) nogo plan "no entries line" ;; esac
	WIFI_OFF=$(plan_get wifi_off)
	VOLUME=$(plan_get volume)
}

# The bytes of LEN at OFF of the installed APK (offsets stay below 2 GiB: the APK is below 4 GiB and the boot files
# come first).
apk_range() { tail -c +$(($1 + 1)) "$R$APK" | head -c "$2"; }

# entries.txt: `oqvr-boot-entries 1`, `user_slot N`, then `file ASSET LEN SHA256` lines.
read_entries() {
	ENTRIES=$(apk_range "$ENT_OFF" "$ENT_LEN") || nogo entries "cannot read the APK"
	[ "$(echo "$ENTRIES" | head -n 1)" = "oqvr-boot-entries 1" ] || nogo entries "entries.txt not found at the plan's offset"
	USER_SLOT=$(echo "$ENTRIES" | sed -n 's/^user_slot \([0-9][0-9]*\)$/\1/p')
	[ -n "$USER_SLOT" ] || nogo entries "entries.txt names no user slot"
}
entry() { echo "$ENTRIES" | awk -v a="$1" '$1 == "file" && $2 == a { print $3, $4; exit }'; }

sha_of() { sha256sum "$1" 2>/dev/null | { read -r s _; echo "$s"; }; }
size_of() { stat -c %s "$1" 2>/dev/null; }
# The volume facts the loader accepts: inode 1 to 2^29-1, size a multiple of 2 MiB from 64 MiB to 32 GiB (awk: the
# shell's arithmetic may be 32-bit), nonce 32 lowercase hex digits
volume_facts_ok() {
	case "$1" in '' | *[!0-9]*) return 1 ;; esac
	case "$2" in '' | *[!0-9]*) return 1 ;; esac
	case "$3" in *[!0-9a-f]*) return 1 ;; esac
	[ ${#3} -eq 32 ] || return 1
	awk -v i="$1" -v s="$2" 'BEGIN { exit !(i > 0 && i < 536870912 && s >= 67108864 && s <= 34359738368 && s % 2097152 == 0) }'
}

# --- root's staging directory ----------------------------------------------------------------------------------
# /data/local/tmp/qkx-stage, root's alone (0700): made if missing (refused if it is a link or not root's 0700
# directory), entered, and its physical path checked after the cd. From then on every staged file is named relative
# to it, so a rename of the path by someone else cannot redirect a write or a load.
TTP=$(cd "$TT" 2>/dev/null && pwd -P)
enter_stage() {
	[ -n "$TTP" ] || nogo stagedir "$T is missing"
	if [ -L "$STAGE_DIR" ]; then
		nogo stagedir "$T/$SD_NAME is a link, not root's directory: remove it and try again"
	elif [ ! -e "$STAGE_DIR" ]; then
		# writes: root's staging directory under /data/local/tmp (0700; removed by cleanup)
		mkdir -m 700 "$STAGE_DIR" 2>/dev/null || nogo stagedir "cannot make $T/$SD_NAME"
	fi
	cd "$STAGE_DIR" 2>/dev/null || nogo stagedir "cannot enter $T/$SD_NAME"
	[ "$(pwd -P)" = "$TTP/$SD_NAME" ] || { cd /; nogo stagedir "$T/$SD_NAME moved while it was entered"; }
	[ "$(stat -c '%u %a' . 2>/dev/null)" = "$OWNER 700" ] ||
		{ cd /; nogo stagedir "$T/$SD_NAME is not root's 0700 directory: remove it and try again"; }
	IN_STAGE=1
}

# Every staged file and the staging directory removed (also the names earlier versions used); the directory only if
# it is still root's 0700 directory at its place (a link there is removed, never followed).
remove_staged() {
	cd / 2>/dev/null
	IN_STAGE=
	for f in $PUBLISHED $LEGACY; do rm -f "${TT:?}/$f" "${TT:?}/$f.tmp" 2>/dev/null; done
	if [ -L "$STAGE_DIR" ]; then
		rm -f "${STAGE_DIR:?}"
	elif [ -d "$STAGE_DIR" ]; then
		if (cd "$STAGE_DIR" 2>/dev/null && [ "$(pwd -P)" = "$TTP/$SD_NAME" ] &&
			[ "$(stat -c '%u %a' . 2>/dev/null)" = "$OWNER 700" ] &&
			for f in $STAGE_FILES; do rm -f "./$f" "./$f.tmp"; done); then
			rmdir "$STAGE_DIR" 2>/dev/null
		fi
	fi
}

# What remains of a launch under /data/local/tmp (names), empty when nothing does.
remains() {
	for f in $PUBLISHED $LEGACY $SD_NAME; do
		if [ -e "$TT/$f" ] || [ -L "$TT/$f" ]; then printf '%s ' "$f"; fi
	done
}

# A staged file (in the staging directory) is a regular file with this sha256.
sha_is() { [ -f "$1" ] && [ ! -L "$1" ] && [ "$(sha_of "$1")" = "$2" ]; }

# One boot file out of the APK into the staging directory as DEST, checked against entries.txt (and against WANT,
# the loader map's sha256, when given).
copy_entry() {
	asset=$1 dest=$2 want=${3:-}
	off=$(awk -v a="$asset" '$1 == "file" && $2 == a { print $3; exit }' "$WORK/plan")
	set -- $(entry "$asset")
	len=${1:-} sha=${2:-}
	case $off in '' | *[!0-9]*) nogo copy "$asset: no offset in the plan" ;; esac
	[ -n "$len" ] && [ -n "$sha" ] || nogo copy "$asset: not in entries.txt"
	[ -z "$want" ] || [ "$want" = "$sha" ] || nogo copy "$asset: its sha256 in entries.txt is not the loader map's"
	rm -f "./$dest" "./$dest.tmp"
	# writes: a boot file in root's staging directory (0600; removed by cleanup)
	apk_range "$off" "$len" > "./$dest.tmp" || nogo copy "$asset: read failed"
	[ "$(sha_of "./$dest.tmp")" = "$sha" ] || { rm -f "./$dest.tmp"; nogo copy "$asset: sha256 differs from entries.txt"; }
	mv -f "./$dest.tmp" "./$dest" || nogo copy "$asset: mv failed"
}

# A staged file moved to the loader's path /data/local/tmp/NAME (the loader opens its inputs only there, by name,
# without following a link): one rename on the same filesystem, then the name checked.
publish() {
	if [ -d "$TT/$1" ] && [ ! -L "$TT/$1" ]; then nogo stage "$T/$1 is a directory: remove it and try again"; fi
	# writes: a loader input under /data/local/tmp (root, 0600; removed by cleanup)
	mv -f "./$1" "$TT/$1" || nogo stage "$1: mv failed"
	published_ok "$1" "$2"
}

# /data/local/tmp/NAME is still the file staged: a regular file (not a link), root's, 0600, with this sha256.
published_ok() {
	[ ! -L "$TT/$1" ] && [ -f "$TT/$1" ] && [ "$(stat -c '%u %a' "$TT/$1" 2>/dev/null)" = "$OWNER 600" ] &&
		[ "$(sha_of "$TT/$1")" = "$2" ] || nogo stage "$T/$1 changed after it was staged"
}

# --- the loader map and the loader's self-check ----------------------------------------------------------------
# The map out of the APK (format 2), checked against entries.txt:
#   oqvr-loaders 2
#   group NAME ASSET SHA256                      the group's loader
#   helper NAME ion_secmap|marker_read ASSET SHA256   the group's two helper modules (both required)
#   kernel PATTERN VSHA|- NAME                   `uname -r` patterns (`*` any run of characters) to groups, in order
# then the loaders for this kernel: LOADERS becomes `GROUP ASSET SHA256 IS_ASSET IS_SHA256 MR_ASSET MR_SHA256 ...`
# (the loader, ion_secmap, marker_read) in the map's order (at most MAX_CANDIDATES), each file checked against
# entries.txt and the plan too.
select_loader() {
	off=$(awk -v a="$LOADER_MAP" '$1 == "file" && $2 == a { print $3; exit }' "$WORK/plan")
	set -- $(entry "$LOADER_MAP")
	len=${1:-} sha=${2:-}
	[ -n "$len" ] && [ -n "$sha" ] || nogo loader "no loader map in entries.txt: this APK cannot launch"
	case $off in '' | *[!0-9]*) nogo loader "no loader map in the plan" ;; esac
	[ "$(apk_range "$off" "$len" | sha256sum | { read -r s _; echo "$s"; })" = "$sha" ] ||
		nogo loader "the loader map differs from entries.txt"
	LMAP=$(apk_range "$off" "$len")
	REL=$(uname -r)
	PVSHA=$(sha_of "$R/proc/version")
	LOADERS=$(echo "$LMAP" | awk -v rel="$REL" -v pv="${PVSHA:-none}" -v max="$MAX_CANDIDATES" '
	function hex64(s) { return length(s) == 64 && s !~ /[^0-9a-f]/ }
	function g2re(p,   i, c, r) { r = "^"
		for (i = 1; i <= length(p); i++) { c = substr(p, i, 1); r = r (c == "*" ? ".*" : (c == "." || c == "+") ? "[" c "]" : c) }
		return r "$" }
	NR == 1 { if ($0 != "oqvr-loaders 2") bad = "first line (an older or newer map format)"; next }
	$1 == "group" && NF == 4 && $2 ~ /^[A-Za-z0-9_.-]+$/ && !($2 in asset) && hex64($4) &&
		($3 == "oqvr/boot/quest_kexec.ko" || $3 ~ /^oqvr\/boot\/loaders\/[A-Za-z0-9_.-]+\.ko$/) { asset[$2] = $3; gsha[$2] = $4; next }
	$1 == "helper" && NF == 5 && ($2 in asset) && ($3 == "ion_secmap" || $3 == "marker_read") && !(($2 SUBSEP $3) in hasset) &&
		($4 == "oqvr/boot/" $3 ".ko" || $4 == "oqvr/boot/helpers/" $2 "/" $3 ".ko") && hex64($5) {
		hasset[$2, $3] = $4; hsha[$2, $3] = $5; next }
	$1 == "kernel" && NF == 4 && $2 ~ /^[A-Za-z0-9._+*-]+$/ && ($3 == "-" || hex64($3)) { nk++; kp[nk] = $2; kv[nk] = $3; kg[nk] = $4; next }
	{ if (bad == "") bad = "line " NR }
	END { if (bad != "") { print "BAD", bad; exit }
		for (g in asset) if (!((g SUBSEP "ion_secmap") in hasset) || !((g SUBSEP "marker_read") in hasset)) {
			print "BAD", "group " g " lacks a helper"; exit }
		out = "OK"; n = 0
		for (i = 1; i <= nk; i++) {
			if (!(kg[i] in asset)) { print "BAD", "kernel row " i " names no group"; exit }
			if (rel !~ g2re(kp[i]) || (kv[i] != "-" && kv[i] != pv) || (kg[i] in used) || n >= max) continue
			used[kg[i]] = 1; n++; g = kg[i]
			out = out " " g " " asset[g] " " gsha[g] " " hasset[g, "ion_secmap"] " " hsha[g, "ion_secmap"] \
				" " hasset[g, "marker_read"] " " hsha[g, "marker_read"] }
		print out }')
	set -- $LOADERS
	[ "${1:-}" = OK ] || nogo loader "the loader map is malformed (${2:-?} ${3:-} ${4:-} ${5:-} ${6:-})"
	shift
	fact kernel_version_sha256 "${PVSHA:--}"
	[ $# -gt 0 ] || nogo loader "no loader in this app is for kernel $REL: $UNSUPPORTED. Nothing was changed"
	LOADERS="$*"
	groups=
	while [ $# -ge 7 ]; do
		g=$1
		for a in "$2 $3" "$4 $5" "$6 $7"; do
			ent=$(entry "${a%% *}")
			[ "${ent#* }" = "${a#* }" ] || nogo loader "loader $g: the sha256 of ${a%% *} in entries.txt is not the map's"
			awk -v a="${a%% *}" '$1 == "file" && $2 == a { f = 1 } END { exit !f }' "$WORK/plan" ||
				nogo loader "loader $g: no offset for ${a%% *} in the plan"
		done
		groups="$groups $g"
		shift 7
	done
	fact loader_candidates "${groups# }"
	say ok loader "kernel $REL: loader${groups}"
}

# The loader KO (in the staging directory) in its self-check mode, with the jump's own parameters (and any more given
# after its sha256 SHA). Passes when the insmod fails (the module never stays), the loader logged exactly one new
# "selfcheck returned" line and it says 0. A kernel that refuses the module (another kernel group's symbol versions)
# logs no such line: a fail. The file's sha256 is checked right before the insmod.
selfcheck() {
	ko=$1 kosha=$2
	shift 2
	SC_WHY=
	# The parameter must be the loader's own: the kernel ignores an unknown parameter, and the full line would then
	# run the loader for real.
	tr '\0' '\n' < "$ko" 2>/dev/null | grep -q '^parmtype=selfcheck_only:bool$' ||
		{ SC_WHY="the loader has no self-check mode"; return 1; }
	[ -e "$R/sys/module/quest_kexec" ] && { SC_WHY="a loader is already loaded"; return 1; }
	before=$(dmesg 2>/dev/null | grep -c 'quest_kexec: selfcheck returned ')
	sha_is "$ko" "$kosha" || { SC_WHY="the loader changed since it was copied"; return 1; }
	# runs: the loader in its self-check mode; it returns an error with nothing opened, staged or changed
	insmod "$ko" image=$T/qkx-Image initrd=$T/qkx-initramfs dtb=$T/qkx-boot.dtb $PARAMS handoff=1 \
		apk_package=$PKG apk="$APK" apk_ino="$INO" apk_size="$SIZE" apk_manifest=$T/qkx-manifest.json "$@" \
		selfcheck_only=1 > /dev/null 2>&1
	rc=$?
	if [ -e "$R/sys/module/quest_kexec" ]; then
		rmmod quest_kexec > /dev/null 2>&1
		SC_WHY="the loader stayed loaded"
		return 1
	fi
	lines=$(dmesg 2>/dev/null | grep 'quest_kexec: selfcheck')
	after=$(echo "$lines" | grep -c 'quest_kexec: selfcheck returned ')
	verdict=$(echo "$lines" | grep 'quest_kexec: selfcheck: release ' | tail -n 1 | sed 's/^.*quest_kexec: selfcheck: //')
	last=$(echo "$lines" | grep 'quest_kexec: selfcheck returned ' | tail -n 1 | sed 's/^.*quest_kexec: selfcheck returned //')
	if [ "$rc" = 0 ]; then
		SC_WHY="insmod succeeded"
	elif [ "$after" != $((before + 1)) ]; then
		SC_WHY="the kernel refused this loader (insmod rc $rc): it is built for another kernel"
	elif [ "$last" != 0 ]; then
		SC_WHY="the loader refused this kernel (self-check $last${verdict:+; $verdict})"
	else
		fact selfcheck "${verdict:-passed}"
		return 0
	fi
	return 1
}

# The chosen group's files: LOADER_GROUP, LOADER_SHA, IS_ASSET, IS_SHA (ion_secmap), MR_ASSET, MR_SHA (marker_read).
pick() { LOADER_GROUP=$1 LOADER_SHA=$3 IS_ASSET=$4 IS_SHA=$5 MR_ASSET=$6 MR_SHA=$7; }

# prepare: the map's loaders for this kernel, each copied out of the APK into the staging directory and
# self-checked; the first that passes becomes qkx.ko, and its group's helpers are copied next to it (ion_secmap.ko,
# qkx_marker.ko), each checked against the map. Nothing else has changed yet; a stop removes the copies.
probe_loaders() {
	set -- $LOADERS
	while [ $# -ge 7 ]; do
		copy_entry "$2" qkx-probe.ko "$3"
		if selfcheck ./qkx-probe.ko "$3"; then
			mv -f ./qkx-probe.ko ./qkx.ko || nogo loader "mv failed"
			pick "$@"
			fact loader "$1 $3"
			say ok selfcheck "loader $1 passed its self-check on kernel $REL"
			copy_entry "$IS_ASSET" ion_secmap.ko "$IS_SHA"
			copy_entry "$MR_ASSET" qkx_marker.ko "$MR_SHA"
			fact helpers "$LOADER_GROUP $IS_SHA $MR_SHA"
			return 0
		fi
		fact selfcheck_failed "$1: $SC_WHY"
		say info selfcheck "loader $1: $SC_WHY"
		rm -f ./qkx-probe.ko
		shift 7
	done
	nogo selfcheck "no loader in this app passed its self-check on kernel $REL: $UNSUPPORTED. Nothing was changed"
}

# jump: the staged qkx.ko must be one of the map's loaders for this kernel; its group's helpers come with it.
staged_loader() {
	s=$(sha_of ./qkx.ko)
	set -- $LOADERS
	while [ $# -ge 7 ]; do
		[ -n "$s" ] && [ "$s" = "$3" ] && { pick "$@"; return 0; }
		shift 7
	done
	nogo stage "qkx.ko is not a loader for kernel $REL: run prepare again"
}

# --- checks -----------------------------------------------------------------------------------------------------
check_root() {
	[ "$(id -u 2>/dev/null)" = 0 ] || nogo root "not running as root (Magisk's su is needed)"
	say ok root "uid 0"
}

check_android() {
	[ "$(getprop sys.boot_completed)" = 1 ] || nogo android "Android has not finished starting; wait and try again"
	vdc checkpoint needsCheckpoint > /dev/null 2>&1
	rc=$?
	[ "$rc" = 0 ] || nogo android "a userdata checkpoint is pending (vdc $rc): restart Android once and try again"
	fact kernel "$(uname -r)"
	[ "$(getprop ro.crypto.uses_fs_ioc_add_encryption_key)" = true ] ||
		say warn android "the file-encryption keyring property is not set as on the tested build: the loader may refuse"
	say ok android "boot completed, no checkpoint pending"
}

check_battery() {
	b=$R/sys/class/power_supply/battery
	read -r cap < "$b/capacity" 2>/dev/null
	read -r tmp < "$b/temp" 2>/dev/null
	case ${cap:-x}${tmp:-x} in *[!0-9-]*) nogo battery "battery level or temperature unreadable" ;; esac
	fact battery "$cap% $tmp"
	[ "$cap" -ge "$MIN_LEVEL" ] || nogo battery "battery $cap %: charge to at least $MIN_LEVEL % first"
	[ "$tmp" -le "$MAX_TEMP" ] || nogo battery "battery temperature $tmp (0.1 C) is above 42.0 C: let the headset cool"
	say ok battery "$cap %, $tmp (0.1 C)"
}

# The loader's window must be plain System RAM (top-level /proc/iomem lines): an overlap with a reserved or secure
# region resets the device.
check_iomem() {
	awk -v lo="$WIN_LO" -v hi="$WIN_HI" '
	function hex(s,   i, c, v) { v = 0; s = tolower(s)
		for (i = 1; i <= length(s); i++) { c = index("0123456789abcdef", substr(s, i, 1)); if (!c) return -1; v = v * 16 + c - 1 }
		return v }
	/^[0-9a-fA-F]+-[0-9a-fA-F]+ : System RAM$/ { split($1, r, "-"); n++; a[n] = hex(r[1]); b[n] = hex(r[2]) }
	END { cur = hex(lo); end = hex(hi); moved = 1
		while (cur < end && moved) { moved = 0
			for (i = 1; i <= n; i++) if (a[i] <= cur && b[i] >= cur) { cur = b[i] + 1; moved = 1 } }
		exit (cur >= end) ? 0 : 1 }' "$R/proc/iomem" ||
		nogo iomem "0x$WIN_LO-0x$WIN_HI is not plain System RAM on this build: a launch would reset the headset"
	say ok iomem "0x$WIN_LO-0x$WIN_HI is System RAM"
}

# The installed APK is the one the app runs from: one base.apk, a plain f2fs install, not incremental; its inode fits
# the handoff's IV scheme. Its sha256 goes into the manifest.
check_apk() {
	paths=$(pm path "$PKG" 2>/dev/null | tr -d '\r' | sed -n 's/^package://p')
	[ "$(echo "$paths" | grep -c .)" = 1 ] || nogo apk "pm path gives no single file (split APKs are not supported)"
	APK=$paths
	echo "$APK" | grep -Eqx "/data/app/~~[A-Za-z0-9_=-]+/$(echo "$PKG" | sed 's/\./\\./g')-[A-Za-z0-9_=-]+/base\.apk" ||
		nogo apk "unexpected install path $APK"
	[ -z "$PLAN_APK" ] || [ "$PLAN_APK" = "$APK" ] || nogo apk "the app runs from $PLAN_APK but pm path says $APK"
	[ "$(stat -f -c %T "$R${APK%/*}" 2>/dev/null)" = f2fs ] || nogo apk "the APK is not on f2fs (adopted storage?)"
	dumpsys package "$PKG" 2>/dev/null | grep -q 'isIncremental=true' &&
		nogo apk "installed incrementally: reinstall with adb install --no-incremental"
	set -- $(stat -c '%i %s' "$R$APK" 2>/dev/null)
	INO=${1:-} SIZE=${2:-}
	[ -n "$INO" ] && [ -n "$SIZE" ] || nogo apk "stat failed"
	awk -v i="$INO" 'BEGIN { exit !(i + 0 < 536870912) }' || nogo apk "inode $INO too large for the handoff"
	APK_SHA=$(sha_of "$R$APK")
	[ -n "$APK_SHA" ] || nogo apk "sha256 failed"
	fact apk "$APK"
	fact apk_ino "$INO"
	fact apk_size "$SIZE"
	fact apk_sha256 "$APK_SHA"
	say ok apk "installed base.apk, $SIZE bytes, inode $INO"
}

wifi_state() { dumpsys wifi 2>/dev/null | grep -m 1 'Wi-Fi is' | sed 's/.*Wi-Fi is //'; }

check_platform() {
	for d in a600000.dwc3 8c0000.qcom,qupv3_2_geni_se; do
		[ -e "$R/sys/bus/platform/devices/$d" ] || say warn platform "$d not found: the loader will refuse the launch safely"
	done
	fact wifi "$(wifi_state)"
}

# The fixed reserved-memory regions of the running Android's device tree (a reg, status okay) against the launch
# device tree's (<work>/reserved.txt, `r BASE SIZE NAME`, made by the app from the APK's boot.dtb): a region Android
# reserves that the launch device tree's regions do not cover means this Android build differs from the tested one,
# and Linux would use that memory as RAM. Reads only; a warning, never a stop.
check_resmem() {
	ref=$WORK/reserved.txt
	if [ ! -f "$ref" ] || [ "$(head -n 1 "$ref")" != "oqvr-reserved 1" ]; then
		say warn resmem "no list of the launch device tree's reserved regions: not compared"
		return 0
	fi
	d=$R$RM
	cells=$(od -An -v -tx1 "$d/#address-cells" "$d/#size-cells" 2>/dev/null | tr -d ' \n')
	if [ "$cells" != 0000000200000002 ]; then
		say warn resmem "Android's reserved-memory node is missing or not 2+2 cells: not compared"
		return 0
	fi
	live=$(for n in "$d"/*; do
		[ -f "$n/reg" ] || continue
		st=
		[ -f "$n/status" ] && st=$(tr -d '\0' < "$n/status")
		case $st in '' | okay | ok) ;; *) continue ;; esac
		echo "live ${n##*/} $(od -An -v -tx1 "$n/reg" | tr -s ' \n' '  ')"
	done)
	set -- $( { grep '^r ' "$ref"; echo "$live"; } | awk '
	function hex(s,   i, c, v) { v = 0; s = tolower(s)
		for (i = 1; i <= length(s); i++) { c = index("0123456789abcdef", substr(s, i, 1)); if (!c) return -1; v = v * 16 + c - 1 }
		return v }
	function short(s) { sub(/^0+/, "", s); return s == "" ? "0" : s }
	$1 == "r" && NF == 4 { no++; ob[no] = hex($2); oe[no] = hex($2) + hex($3); next }
	$1 == "live" { nb = NF - 2
		if (nb % 16) { odd++; next }
		for (k = 0; k < nb; k += 16) { a = ""; s = ""
			for (j = 0; j < 8; j++) { a = a $(3 + k + j); s = s $(11 + k + j) }
			nl++; ln[nl] = $2; la[nl] = a; ls[nl] = s; lb[nl] = hex(a); le[nl] = hex(a) + hex(s) } }
	END { miss = 0; out = ""
		for (i = 1; i <= nl; i++) { if (le[i] <= lb[i]) continue
			cur = lb[i]; moved = 1
			while (cur < le[i] && moved) { moved = 0
				for (k = 1; k <= no; k++) if (ob[k] <= cur && oe[k] > cur) { cur = oe[k]; moved = 1 } }
			if (cur < le[i]) { miss++; if (miss <= 4) out = out " " ln[i] "=0x" short(la[i]) "+0x" short(ls[i]) } }
		print nl + 0, no + 0, miss + odd, out }')
	total=${1:-0} ours=${2:-0} miss=${3:-0}
	shift 3 2>/dev/null
	fact resmem "android $total, launch dtb $ours, not covered $miss $*"
	if [ "$ours" = 0 ]; then
		say warn resmem "the launch device tree's list is empty: not compared"
	elif [ "$miss" = 0 ]; then
		say ok resmem "Android's $total fixed reserved regions all lie in the launch device tree's reserved memory"
	else
		say warn resmem "this Android build reserves memory the launch device tree does not ($miss: $*): it differs from the tested build, and Linux would use that memory as RAM"
	fi
	return 0
}

checks() {
	check_root
	check_android
	check_battery
	check_iomem
	check_apk
	check_platform
}

# --- quiesce (the same steps as the reviewed host-driven launch) ------------------------------------------------
gdsc() {
	for r in "$R"/sys/class/regulator/regulator.*; do
		[ "$(cat "$r/name" 2>/dev/null)" = mdss_core_gdsc ] && cat "$r/state" 2>/dev/null
	done
}

# GIC lines 615 (i2c) and 617 (the syncboss UART) must not advance over a second: the syncboss link idle.
qup2_counts() {
	grep -E 'GICv3 (615|617) ' "$R/proc/interrupts" 2>/dev/null |
		awk '{ s = 0; for (i = 2; i <= NF; i++) { if ($i !~ /^[0-9]+$/) break; s += $i } printf "%s=%d ", $1, s }'
}

wifi_off() {
	st=$(wifi_state)
	if [ "$st" != enabled ]; then
		say ok wifi "Android Wi-Fi is ${st:-unknown}"
		return
	fi
	if [ "$WIFI_OFF" != 1 ]; then
		say warn wifi "Android Wi-Fi is on and the option to turn it off is off"
		return
	fi
	CHANGED=1
	WIFI_WAS_ON=1
	fact wifi_was_on 1
	# writes: Android's Wi-Fi setting, off (back on after the return or a failed launch)
	cmd wifi set-wifi-enabled disabled > /dev/null 2>&1 || svc wifi disable > /dev/null 2>&1
	i=0
	while [ $i -lt 10 ]; do
		[ "$(wifi_state)" = disabled ] && { say ok wifi "Android Wi-Fi turned off"; return; }
		sleep 1
		i=$((i + 1))
	done
	say warn wifi "Android Wi-Fi did not turn off within 10 s"
}

# The display is awake: its power domain reads enabled, or Android reports itself awake with every screen on (the
# domain's sysfs state can read disabled while the panel shows a picture).
display_awake() {
	[ "$(gdsc)" = enabled ] && return 0
	dumpsys power 2>/dev/null | grep -q 'mWakefulness=Awake' || return 1
	d=$(dumpsys display 2>/dev/null | grep -E 'mScreenState=')
	[ -n "$d" ] && ! echo "$d" | grep -qv 'mScreenState=ON'
}

quiesce() {
	if ! display_awake; then
		# writes: the wake key (wakes a sleeping display; does nothing on an awake one)
		input keyevent 224 > /dev/null 2>&1
		i=0
		while [ $i -lt 10 ] && ! display_awake; do sleep 1; i=$((i + 1)); done
		display_awake || nogo display "the display stays off: put the headset on, or cover its proximity sensor, and try again"
	fi
	if [ "$(gdsc)" = enabled ]; then
		say ok display "display power domain on"
	else
		say ok display "display awake (Android awake, screen on; power domain reads $(gdsc))"
	fi

	a=$(qup2_counts)
	sleep 1
	b=$(qup2_counts)
	if [ -z "$a" ]; then
		say warn qup2 "the syncboss interrupt lines were not found on this build"
	elif [ "$a" != "$b" ]; then
		nogo qup2 "the syncboss link is busy ($a-> $b)"
	else
		say ok qup2 "syncboss link idle"
	fi

	CHANGED=1
	# writes: stops Android's serial service for the syncboss UART (runtime; back at the next Android start)
	stop vendor.catty-1-0 > /dev/null 2>&1
	[ "$(getprop init.svc.vendor.catty-1-0)" = stopped ] || nogo catty "vendor.catty-1-0 did not stop"
	ls -l "$R"/proc/*/fd 2>/dev/null | grep -q ttyHS14 && nogo catty "something still holds ttyHS14"
	say ok catty "stopped, ttyHS14 free"

	for svc in trackingservice cameraserver; do
		# writes: stops the camera users (runtime; back at the next Android start)
		stop "$svc" > /dev/null 2>&1
		i=0
		while [ $i -lt 5 ] && [ "$(getprop "init.svc.$svc")" != stopped ]; do sleep 1; i=$((i + 1)); done
		st=$(getprop "init.svc.$svc")
		if [ "$st" = stopped ]; then say ok cameras "$svc stopped"; else say warn cameras "$svc is ${st:-unknown}"; fi
	done

	# writes: a wake lock named qkx (runtime) keeps Android out of autosleep while the display is off
	echo qkx > "$R/sys/power/wake_lock"
	grep -qw qkx "$R/sys/power/wake_lock" || nogo wakelock "the qkx wake lock is not held"
	say ok wakelock "held"
}

# The secure ION ranges, captured as late as possible: ion_secmap.ko (the chosen group's) prints them between
# `ionsec: begin` and `ionsec: total` and refuses to stay loaded. Only this load's block counts: exactly one new
# `begin` line since the load, a complete block after it; anything else (the kernel refused the module, a log that
# wrapped, a block cut short) is a stop.
ionsec() {
	[ -e "$R/sys/module/ion_secmap" ] && nogo ionsec "ion_secmap is already loaded"
	nb=$(dmesg 2>/dev/null | grep -c 'ionsec: begin')
	sha_is ./ion_secmap.ko "$IS_SHA" || nogo ionsec "ion_secmap.ko changed since it was copied"
	# runs: ion_secmap lists the secure ranges in the kernel log and refuses to stay loaded
	insmod ./ion_secmap.ko > /dev/null 2>&1
	rc=$?
	if [ -e "$R/sys/module/ion_secmap" ]; then
		rmmod ion_secmap > /dev/null 2>&1
		nogo ionsec "ion_secmap stayed loaded (insmod rc $rc): the secure ranges are unknown"
	fi
	log=$(dmesg 2>/dev/null)
	na=$(echo "$log" | grep -c 'ionsec: begin')
	[ "$na" = $((nb + 1)) ] ||
		nogo ionsec "ion_secmap did not run (insmod rc $rc; the kernel refused it, or the log wrapped): the secure ranges are unknown"
	ranges=$(echo "$log" | awk '
		/ionsec: begin/ { out = ""; done = 0; next }
		/ionsec: total / { done = 1; next }
		!done && match($0, /ionsec: 0x[0-9a-f]+-0x[0-9a-f]+/) { out = out substr($0, RSTART + 8, RLENGTH - 8) " " }
		END { print (done ? "OK " out : "CUT") }')
	set -- $ranges
	[ "${1:-}" = OK ] || nogo ionsec "ion_secmap's list was cut short: the secure ranges are unknown"
	shift
	[ $# -gt 0 ] || nogo ionsec "ion_secmap returned no ranges: the jump could touch secure memory"
	for r in "$@"; do echo "OQVR_IONSEC $r"; done
	say ok ionsec "$# secure ranges"
}

display_off() {
	AUTOMATION_OFF=1
	DISPLAY_SLEPT=1
	# writes: the VR power manager's automation off and the sleep key: Android blanks the display itself
	am broadcast -a com.oculus.vrpowermanager.automation_disable > /dev/null 2>&1
	input keyevent 223 > /dev/null 2>&1
	i=0
	while [ $i -lt 5 ]; do
		p=$(dumpsys power 2>/dev/null | grep -E 'mWakefulness=|mHoldingDisplaySuspendBlocker=')
		d=$(dumpsys display 2>/dev/null | grep -E 'mScreenState=')
		if echo "$p" | grep -q 'mWakefulness=Asleep' && echo "$p" | grep -q 'mHoldingDisplaySuspendBlocker=false' &&
			[ -n "$d" ] && ! echo "$d" | grep -qv 'mScreenState=OFF'; then
			return 0
		fi
		sleep 1
		i=$((i + 1))
	done
	return 1
}

undo() {
	# writes: drops the qkx wake lock; removes the staged files and the staging directory
	echo qkx > "$R/sys/power/wake_unlock" 2>/dev/null
	remove_staged
	if [ -n "$AUTOMATION_OFF" ]; then
		# writes: the VR power manager's automation back on (display_off turned it off)
		am broadcast -a com.oculus.vrpowermanager.automation_enable > /dev/null 2>&1
	fi
	# writes: the wake key, after a stop once the display went to sleep (does nothing on an awake display)
	[ -n "$DISPLAY_SLEPT" ] && input keyevent 224 > /dev/null 2>&1
	if [ "$WIFI_WAS_ON" = 1 ]; then
		# writes: Android's Wi-Fi setting back on
		cmd wifi set-wifi-enabled enabled > /dev/null 2>&1 || svc wifi enable > /dev/null 2>&1
		say info wifi "Android Wi-Fi turned back on"
	fi
}

# --- verbs ------------------------------------------------------------------------------------------------------
v_check() {
	read_plan
	checks
	read_entries
	select_loader
	check_resmem
	say ok check "ready to launch"
}

v_prepare() {
	read_plan
	checks
	read_entries
	select_loader
	check_resmem
	enter_stage
	# What an earlier launch left (loader inputs, staged files) goes before anything is probed.
	left=
	for f in $PUBLISHED $LEGACY; do
		if [ -e "$TT/$f" ] || [ -L "$TT/$f" ]; then left="$left $f"; fi
	done
	for f in $STAGE_FILES; do
		if [ -e "./$f" ] || [ -e "./$f.tmp" ]; then left="$left $SD_NAME/$f"; fi
	done
	if [ -n "$left" ]; then
		for f in $PUBLISHED $LEGACY; do rm -f "${TT:?}/$f" "${TT:?}/$f.tmp"; done
		for f in $STAGE_FILES; do rm -f "./$f" "./$f.tmp"; done
		say info stage "removed an earlier launch's files:$left"
	fi
	loader_params
	probe_loaders
	wifi_off
	quiesce
	CHANGED=1
	copy_entry oqvr/boot/kernel.img qkx-Image
	copy_entry oqvr/boot/initramfs.img qkx-initramfs.base
	say ok copy "boot files copied out of the APK and checked"
	ionsec
	say ok prepare "prepared"
}

made() { awk -v n="$1" '$1 == "made" && $2 == n { print $3, $4; exit }' "$WORK/plan"; }
# One of the app's files (<work>/NAME) copied into the staging directory as DEST, then checked there against the
# plan's length and sha256 (the app's copy is never used after the check).
stage_made() {
	set -- "$1" "$2" $(made "$1")
	[ -n "${3:-}" ] && [ -n "${4:-}" ] || nogo stage "$1: not in the plan"
	[ -f "$WORK/$1" ] && [ ! -L "$WORK/$1" ] || nogo stage "$1: not a plain file in the work directory"
	rm -f "./$2"
	# writes: a copy in root's staging directory (0600; removed by cleanup)
	cat < "$WORK/$1" > "./$2" || nogo stage "$1: copy failed"
	[ "$(size_of "./$2")" = "$3" ] && [ "$(sha_of "./$2")" = "$4" ] || nogo stage "$1 differs from the plan"
}

# The loader's parameters as built into the APK (the reviewed jump line), plus the handoff's. A parameter name is
# compared with `-` read as `_` (the kernel treats the two as the same in parameter names); a bare name counts too
# (a bool parameter without a value is set).
loader_params() {
	copy_entry oqvr/boot/loader-params.txt qkx-params.txt
	PARAMS=$(head -n 1 ./qkx-params.txt)
	rm -f ./qkx-params.txt
	echo "$PARAMS" | grep -q '[^A-Za-z0-9_=,./ -]' && nogo params "loader-params.txt has unexpected characters"
	nexec=0
	for w in $PARAMS; do
		n=$(echo "${w%%=*}" | tr - _)
		case $n in
		execute)
			[ "$w" = execute=1 ] || nogo params "loader-params.txt sets $w"
			nexec=$((nexec + 1)) ;;
		image | initrd | dtb | handoff | apk | apk_* | extra | extra_* | key_selftest | raw_read_ok | test_* | \
		selfcheck_only | preflight_only | warm_reset_test | watchdog_control | post_shutdown_probe | bypass_resolve_only)
			nogo params "loader-params.txt sets $w" ;;
		esac
	done
	[ "$nexec" = 1 ] || nogo params "loader-params.txt lacks execute=1 (once)"
}

v_jump() {
	read_plan
	CHANGED=1
	WIFI_WAS_ON=$(plan_get wifi_was_on)
	checks
	read_entries
	select_loader
	enter_stage
	for f in qkx-Image qkx-initramfs.base qkx.ko qkx_marker.ko; do
		[ -f "./$f" ] || nogo stage "$f missing: run prepare first"
	done
	staged_loader
	loader_params
	stage_made boot.dtb qkx-boot.dtb
	stage_made manifest.json qkx-manifest.json
	[ "$(size_of ./qkx-boot.dtb)" -le "$DTB_MAX" ] || nogo stage "the DTB is over the handoff's limit"
	[ "$(size_of ./qkx-manifest.json)" -le "$MANIFEST_MAX" ] || nogo stage "the manifest is over 64 KiB"
	grep -q "\"sha256\": \"$APK_SHA\"" ./qkx-manifest.json || nogo stage "the manifest does not name this APK's sha256"
	grep -q "\"size\": $SIZE," ./qkx-manifest.json || nogo stage "the manifest does not name this APK's size"
	# The initramfs: the APK's archive, then the user's settings in their fixed slot (the DTB's initrd end is set
	# for exactly this length).
	set -- $(made user.gz)
	[ "${1:-}" = "$USER_SLOT" ] || nogo stage "user.gz is not the $USER_SLOT-byte slot"
	stage_made user.gz qkx-user.gz
	# An app launch names the settings in the manifest (Linux then keeps its USB shell off if they do not arrive):
	# it must be this slot.
	if grep -q '"user_bundle"' ./qkx-manifest.json; then
		tr -d '\n' < ./qkx-manifest.json |
			grep -q "\"user_bundle\": { *\"size\": $USER_SLOT, *\"sha256\": \"$(sha_of ./qkx-user.gz)\" *}" ||
			nogo stage "the manifest's user_bundle is not this user.gz"
	fi
	base=$(size_of ./qkx-initramfs.base)
	rm -f ./qkx-initramfs
	# writes: the loader's initramfs in root's staging directory (0600)
	cat ./qkx-initramfs.base ./qkx-user.gz > ./qkx-initramfs || nogo stage "initramfs: write failed"
	rm -f ./qkx-user.gz ./qkx-initramfs.base
	[ "$(size_of ./qkx-initramfs)" = $((base + USER_SLOT)) ] || nogo stage "initramfs: wrong length"
	# The user's files (this headset's firmware and calibration), if the app made them: the loader's extra file,
	# mapped beside the APK; the manifest must name it with this size and sha256.
	EXTRA=
	XSHA=
	set -- $(made user-files.cpio)
	if [ -n "${1:-}" ]; then
		awk -v n="$1" -v m="$EXTRA_MAX" 'BEGIN { exit !(n + 0 > 0 && n + 0 <= m + 0) }' ||
			nogo stage "user-files.cpio is not 1 byte to 64 MiB"
		stage_made user-files.cpio qkx-user.cpio
		XSIZE=$(size_of ./qkx-user.cpio)
		XSHA=$(sha_of ./qkx-user.cpio)
		tr -d '\n' < ./qkx-manifest.json | grep -q "\"name\": \"qkx-user.cpio\", *\"size\": $XSIZE, *\"sha256\": \"$XSHA\"" ||
			nogo stage "the manifest does not name the user's files with their size and sha256"
	fi
	# The APK's files and the loader once more, in the staging directory.
	set -- $(entry oqvr/boot/kernel.img)
	KSHA=${2:-x}
	sha_is ./qkx-Image "$KSHA" || nogo stage "qkx-Image changed since prepare"
	sha_is ./qkx_marker.ko "$MR_SHA" || nogo stage "qkx_marker.ko changed since prepare"
	sha_is ./qkx.ko "$LOADER_SHA" || nogo stage "qkx.ko changed since prepare"
	ISHA=$(sha_of ./qkx-initramfs)
	DSHA=$(sha_of ./qkx-boot.dtb)
	MSHA=$(sha_of ./qkx-manifest.json)
	# Out to the loader's paths, each checked there.
	publish qkx-Image "$KSHA"
	publish qkx-initramfs "$ISHA"
	publish qkx-boot.dtb "$DSHA"
	publish qkx-manifest.json "$MSHA"
	if [ -n "$XSHA" ]; then
		publish qkx-user.cpio "$XSHA"
		set -- $(stat -c '%i %s' "$TT/qkx-user.cpio" 2>/dev/null)
		XINO=${1:-}
		[ -n "$XINO" ] && [ "${2:-}" = "$XSIZE" ] || nogo stage "qkx-user.cpio: stat failed"
		awk -v i="$XINO" 'BEGIN { exit !(i + 0 < 536870912) }' || nogo stage "qkx-user.cpio: inode $XINO too large for the handoff"
		EXTRA="extra=$T/qkx-user.cpio extra_ino=$XINO extra_size=$XSIZE"
		say ok files "the user's files staged ($XSIZE bytes)"
	else
		rm -f "${TT:?}/qkx-user.cpio"
		say info files "no user's files: Linux uses what its image carries"
	fi
	# The read-write volume, if the app asks for it: oqvr-volume checks it (pin, extents, every canary) and gives
	# its inode, size and nonce, which bind the loader to this file. Only a loader that knows the volume gets it.
	if [ "${VOLUME:-0}" = 1 ]; then
		if ! tr '\0' '\n' < ./qkx.ko 2>/dev/null | grep -q '^parmtype=volume:charp$'; then
			say warn volume "this loader cannot map the volume: Linux starts without it"
		else
			# writes: the APK's volume tool copied into root's staging directory, checked against entries.txt, run
			# once and removed (the app's copy is never run as root)
			set -- $(entry oqvr/bin/oqvr-volume.bin)
			vout="OQVR_VOLUME stop this APK has no volume tool"
			if [ -n "${2:-}" ] && cp "${0%/*}/oqvr-volume.bin" ./qkx-volume-tool 2>/dev/null &&
				chmod 700 ./qkx-volume-tool && sha_is ./qkx-volume-tool "$2"; then
				vout=$(./qkx-volume-tool check 2>/dev/null)
			elif [ -n "${2:-}" ]; then
				vout="OQVR_VOLUME stop the volume tool differs from entries.txt"
			fi
			rm -f ./qkx-volume-tool
			vfact() { echo "$vout" | sed -n "s/^OQVR_VOLUME_FACT $1 \([0-9a-f]*\)$/\1/p" | head -n 1; }
			VINO=$(vfact ino) VSIZE=$(vfact size) VNONCE=$(vfact nonce)
			if ! echo "$vout" | grep -qx 'OQVR_VOLUME_END 0'; then
				say warn volume "the volume check did not pass ($(echo "$vout" | sed -n 's/^OQVR_VOLUME stop //p' | head -n 1)): Linux starts without it"
			elif ! volume_facts_ok "$VINO" "$VSIZE" "$VNONCE"; then
				say warn volume "the volume check gave values the loader would refuse: Linux starts without it"
			else
				EXTRA="$EXTRA volume=/data/misc/oqvr/rw-volume.img volume_ino=$VINO volume_size=$VSIZE volume_nonce=$VNONCE"
				say ok volume "the volume ($(awk -v s="$VSIZE" 'BEGIN { printf "%d", s / 1048576 }') MiB) goes along"
			fi
		fi
	fi
	sync
	say ok stage "loader inputs staged and checked"
	# The loader's self-check once more, with the jump's whole line, right before the display goes off.
	selfcheck ./qkx.ko "$LOADER_SHA" $EXTRA || nogo selfcheck "loader $LOADER_GROUP: $SC_WHY: $UNSUPPORTED. Nothing was launched"
	say ok selfcheck "loader $LOADER_GROUP passed its self-check with the jump's parameters"
	fact reset_reason "$(dmesg 2>/dev/null | grep -iE 'Power-off reason' | tail -n 1 | sed 's/^\[[^]]*\] *//')"

	say info jump "the display goes dark now; to return to Android later, hold the power key 3-6 s"
	display_off || { input keyevent 224 > /dev/null 2>&1; nogo display "the display did not go to sleep"; }
	sha_is ./qkx_marker.ko "$MR_SHA" || { input keyevent 224 > /dev/null 2>&1; nogo stage "qkx_marker.ko changed"; }
	# writes: clears the previous retained log (the marker module stays loaded only for this)
	insmod ./qkx_marker.ko clear=1 > /dev/null 2>&1
	rmmod marker_read > /dev/null 2>&1
	# The loader's inputs checked one last time, right before the loader opens them.
	for a in "qkx-Image $KSHA" "qkx-initramfs $ISHA" "qkx-boot.dtb $DSHA" "qkx-manifest.json $MSHA" ${XSHA:+"qkx-user.cpio $XSHA"}; do
		published_ok "${a%% *}" "${a#* }"
	done
	if [ -n "$XSHA" ]; then
		set -- $(stat -c '%i %s' "$TT/qkx-user.cpio" 2>/dev/null)
		[ "${1:-}" = "$XINO" ] || nogo stage "qkx-user.cpio was replaced"
	fi
	sha_is ./qkx.ko "$LOADER_SHA" || nogo stage "qkx.ko changed"
	# writes: the loader; with execute=1 it does not return when the jump happens
	insmod ./qkx.ko image=$T/qkx-Image initrd=$T/qkx-initramfs dtb=$T/qkx-boot.dtb $PARAMS handoff=1 \
		apk_package=$PKG apk="$APK" apk_ino="$INO" apk_size="$SIZE" apk_manifest=$T/qkx-manifest.json $EXTRA
	rc=$?
	dmesg 2>/dev/null | grep quest_kexec | tail -n 5 | sed 's/^/OQVR_FACT loader /'
	rmmod quest_kexec > /dev/null 2>&1
	input keyevent 224 > /dev/null 2>&1
	nogo jump "the loader returned (insmod rc $rc) without jumping: nothing was launched"
}

# After a launch that did not happen, a verb that ended part-way, and after the return to Android: everything staged
# removed, the wake lock dropped, the VR power manager's automation back on, Android Wi-Fi on if asked. RC 1 (and the
# names) when something stays, so the app keeps its note and tries again.
v_cleanup() {
	[ "${1:-}" = wifi-on ] && WIFI_WAS_ON=1
	AUTOMATION_OFF=1
	undo
	left=$(remains)
	if [ -n "$left" ]; then
		say warn cleanup "not removed: $left(under $T)"
		echo "OQVR_LAUNCH_END 1"
		exit 1
	fi
	say ok cleanup "staged files removed"
}

[ "$(id -u 2>/dev/null)" = 0 ] || { say stop root "not running as root"; echo "OQVR_LAUNCH_END 1"; exit 1; }
VERB=${1:-}
WORK=${2:-}
case $VERB in
check | prepare | jump)
	case $WORK in /data/user/0/$PKG/* | /data/data/$PKG/*) ;; *) [ -n "$R" ] || nogo args "work directory $WORK is not the app's" ;; esac
	"v_$VERB"
	;;
cleanup) v_cleanup "$WORK" ;;
*) echo "usage: launch.sh check|prepare|jump WORK | cleanup [wifi-on]" >&2; exit 2 ;;
esac
echo "OQVR_LAUNCH_END 0"
