#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# launch.sh: the root half of the app's Launch. The app (MainActivity, Launcher) runs it through su:
#
#   su -c "sh <files>/bin/launch.sh check   <work>"    read-only checks (and the loader map); changes nothing
#   su -c "sh <files>/bin/launch.sh prepare <work>"    the checks again, the loader's self-check, Android Wi-Fi off,
#                                                      the quiesce, the boot files copied out of the installed APK,
#                                                      the secure ION ranges, the battery pack's age state and
#                                                      the display panel's compatible for Linux's device tree
#   su -c "sh <files>/bin/launch.sh jump    <work>"    the app-made files staged, the loader's self-check once more,
#                                                      the display off, the secure ranges once more, the loader
#   su -c "sh <files>/bin/launch.sh cleanup [wifi-on|wifi-keep]"  what a launch changed undone (after a launch that did
#                                                      not happen, and after the return to Android): the staged files,
#                                                      the wake lock, and Android Wi-Fi turned back on when the launch
#                                                      turned it off (its own record, or the app's: wifi-on), unless
#                                                      the user wants it left off (wifi-keep)
#   su -c "sh <files>/bin/launch.sh selfcheck"       the app's self-check: check's root, Android, battery, memory
#                                                      window, APK and platform checks, each reported on its own;
#                                                      changes nothing
#
# <work> is the app's own directory for one launch. The app writes <work>/plan:
#   apk PATH                  the installed base.apk the app runs from (must equal `pm path`)
#   app PID                   optional: the app's process, which `prepare` leaves a watch on (below)
#   entries OFF LEN           assets/oqvr/boot/entries.txt in that APK (the boot files' lengths and sha256)
#   file ASSET OFF            each boot file's offset in the APK (its length and sha256 come from entries.txt),
#                             including the loader map oqvr/boot/loaders.txt and every loader it names
#   wifi_off 1|0              turn Android Wi-Fi off before the launch (the app's option)
#   volume 1|0                give Linux the app's read-write volume (oqvr-volume.bin) if there is one; the loader maps
#                             it last and checks it again, and a failing volume check only leaves it out of the jump.
#                             Only on an Android kernel compared for it (volume_kernel)
#   volume_required MIB       only with `volume 1`: this launch needs the volume, of MIB MiB or more. `prepare` checks it
#                             before Android's Wi-Fi goes off and `jump` before the display goes dark; without a usable
#                             one either stops, with what was found, what is needed and what to do. The loader gets
#                             volume_required=1: its self-check looks at the volume too, and it refuses the jump rather
#                             than leave the volume out. No such line: the volume is optional, as above
#   addon 1|0                 give Linux the read-only add-on image (/data/misc/oqvr/addon.sqfs, oqvr-volume.bin
#                             addon-check) if there is one: `prepare` checks it and gives its size and sha256 as facts
#                             (addon_ok 1 when it goes along), the app names it in the manifest and the plan (`made
#                             addon.sqfs SIZE SHA256`), and `jump` checks it again against those before the loader maps
#                             it read-only. A failing check in `prepare` only leaves it out; a change after it stops the jump
# and, before `jump`, the files it made from them: boot.dtb (the APK's DTB with the secure ranges reserved),
# user.gz (the user's settings, a gzip'd cpio padded to the slot entries.txt names), manifest.json (the
# userdata handoff's manifest) and, if the user's firmware and calibration go along, user-files.cpio (the loader's
# extra file), each listed in the plan as `made NAME LEN SHA256`, and reserved.txt again, now that boot.dtb's: `jump`
# lists the secure ranges once more and stops when one is not in it. Before `check` it writes reserved.txt: the APK's
# device tree's fixed reserved-memory regions, which check and prepare compare with the running Android's (a
# difference is a warning, never a stop), and which must hold every memory pool Android's kernel placed itself (one
# outside them stops prepare).
#
# One prepare, jump or cleanup at a time: each puts its mark (qkx-run.BOOT.PID.START, an empty file) into the staging
# directory before anything else, then looks for the mark of another process that still runs, and takes its own away as
# its last act. A prepare or jump that finds one stops, and cleanup waits for it (RUN_WAIT seconds at most).
# When the app goes away (its end of the output closes) prepare and jump stop at their next line and undo what they
# changed, as after a stop; cleanup goes on to its end. Every Android command that asks a system service has a time
# limit (bounded), so a service that does not answer ends as a stop or a warning, never as a wait without end.
#
# Between prepare and jump no step runs, and an app killed there could undo nothing. So a prepare that passes leaves a
# process of its own (`watch PID START RECORD`, this script again) that looks once a second whether the app still runs and
# what this prepare changed is still to be undone (the services' record). When the app is gone, or after WATCH_MAX
# seconds, it does what `cleanup` does, waiting for a step still at work like any clean-up; when the record is gone or
# another launch's, or Linux has started, it has nothing to do and ends. It runs with the root it was started with: no
# new grant is needed. A restart of Android in between leaves only Wi-Fi off and the staged files (the services, the wake
# lock and the modules go with it): those wait for the app's next start with root.
#
# Every line it prints for the app: `OQVR_LAUNCH ok|warn|stop|info STEP TEXT`, `OQVR_FACT KEY VALUE`,
# `OQVR_IONSEC START-END`, `OQVR_MARK STEP SECONDS` (a timing mark: the step just done and /proc/uptime's first field,
# the clock of the app's own marks), and last `OQVR_LAUNCH_END RC`. A stop ends the verb with RC 1 before anything is armed;
# after `prepare` has changed something, a stop also undoes it. The undo looks at each thing it puts back; what is not
# back is named in the fact `undo_left` (none: all is back), and `cleanup` then ends with RC 1: the app tries again.
#
# What it writes: root's own staging directory /data/local/tmp/qkx-stage (0700: every file is copied, checked and
# loaded there, named relative to it, so no one else can plant a link or swap a file between a check and its use);
# the loader's input files directly under /data/local/tmp (the only place the loader opens them, by name: each moved
# there from the staging directory in one rename and checked again right before the loader; root, 0600, removed by
# cleanup); in the staging directory also the running step's mark, and two records that stay there until what they name is
# undone (that Wi-Fi was on; the services the quiesce stops, with their init states); Android's Wi-Fi setting (off, and
# back on by the undo when it was on); runtime state that a restart of Android resets (stopped services, started again
# by the undo when they were running before, a wake lock, the VR power manager's automation, the display asleep, loaded
# modules). Never a partition, /system, /vendor, /persist or the root tool's files. The Wi-Fi credential and the
# password hash in user.gz are never printed.
#
# /data/local/tmp belongs to Android's shell user (0771), so that user can rename or replace any name in it; the
# loader takes its inputs only from there. What stays: the time between the last check of those names and the
# loader opening them (no wait in between). The extra file is also bound to its inode (extra_ino), the APK to its
# own (apk_ino); the kernel, initramfs, device tree and manifest are bound by that last check only.
#
# The loader: the APK carries one kexec loader build per Android kernel group, with that group's two helper modules
# (ion_secmap.ko, marker_read.ko), and a map (oqvr/boot/loaders.txt) from `uname -r` patterns (and optionally the
# sha256 of /proc/version) to them. The script takes the map's matching loaders in order and runs each in its
# self-check mode (selfcheck_only=1: the loader checks its parameters, this kernel, the devices and /data as the jump
# will use them, then returns an error with nothing staged or changed; it never stays loaded); the first that passes is
# the one used, with its group's helpers. A kernel the map does not know gets a warning and every loader tried: the
# kernel refuses a loader of another group, and the self-check refuses one that does not fit. None that passes is a stop
# before anything changes.
#
# Android's shell is mksh: its arithmetic is 32-bit, so every address and large number is compared in awk.
# Test mode: with OQVR_TEST_ROOT (a directory holding the file OQVR_TEST_ROOT) every device path is under it.
umask 077
PKG=org.openquestvr.userspace
T=/data/local/tmp
MIN_LEVEL=40                 # battery percent: the launch needs at least this much (Linux charges at most 0.5 A)
MAX_TEMP=420                 # battery temperature in 0.1 C: no launch above 42.0 C
# Linux's own low-battery stop, read on the pack gauge (bq27z561, the gauge Linux reads): no launch under GAUGE_MIN_PCT
# or GAUGE_MIN_MV, so a pack whose percentage reads high cannot launch into an immediate return. Android's level above is
# the PMIC gauge's; on a worn pack the two percentages differ.
GAUGE=/sys/class/power_supply/bq27z561-0
GAUGE_MIN_PCT=10
GAUGE_MIN_MV=3500
STATE_WAIT=2                 # seconds for reading each of the pack's two states, at most
WIN_LO=90000000              # the loader's window (Image, metadata, initramfs, DTB, key page): plain System RAM
WIN_HI=93400000
DTB_MAX=2093056              # the loader's DTB limit with the handoff: 2 MiB - 4 KiB
MANIFEST_MAX=65536
EXTRA_MAX=67108864           # the loader's limit for its extra file (the user's files)
RM=/sys/firmware/devicetree/base/reserved-memory
MODEL=/sys/firmware/devicetree/base/model
LOADER_MAP=oqvr/boot/loaders.txt
MAX_CANDIDATES=4             # the most loaders tried on one kernel
RUN_MARK=qkx-run             # the running step's mark in the staging directory: qkx-run.BOOT.PID.START
WATCH_MAX=600                # seconds the watch waits for the app to go on to jump: making its files takes a few
RUN_WAIT=150                 # seconds cleanup waits for a step still running (an undo's own limits add up to about this)
SPACE_SPARE=67108864         # bytes that must stay free on /data beside the launch's own files
SD_NAME=qkx-stage            # root's staging directory under /data/local/tmp
# The loader's inputs under /data/local/tmp (published from the staging directory), the files only ever kept in the
# staging directory, and the names earlier versions of this script staged directly under /data/local/tmp.
PUBLISHED="qkx-Image qkx-initramfs qkx-boot.dtb qkx-manifest.json qkx-user.cpio"
STAGE_FILES="$PUBLISHED qkx.ko qkx-probe.ko qkx_marker.ko ion_secmap.ko qkx-params.txt qkx-reserved.txt qkx-initramfs.base qkx-user.gz qkx-volume-tool"
LEGACY="qkx.ko qkx-probe.ko qkx_marker.ko ion_secmap.ko qkx-initramfs.base qkx-params.tmp qkx-user.tmp"
SVC_NAMES="vendor.catty-1-0 trackingservice cameraserver"   # the services the quiesce stops, in its order
# Records in the staging directory, each removed only once what it names is undone: the services' states before the
# quiesce, and that Android Wi-Fi was on (an empty file).
SVC_FILE=qkx-services.txt
WIFI_FILE=qkx-wifi.txt
UNSUPPORTED="this Quest OS build is not supported yet: report it (on Discord, with the app's report) so a loader can be added"
UNSUPPORTED_PANEL="Report it (on Discord, with the app's report) so it can be added"
# The panels whose start-up registers Linux's panel driver has: a line each with the boot loader's name (a shell pattern)
# and the compatible Linux's device tree must have for it. Sharp's DVT panel at each rate, BOE's and JDI's by full name:
# another version of a panel has other registers.
PANELS="mdss_dsi_sharp_4k_*Hz_dsc_dvt_video oculus,hollywood-sharp-dvt-panel
mdss_dsi_boe_4k_72Hz_dsc_video oculus,hollywood-boe-panel
mdss_dsi_boe_4k_80Hz_dsc_video oculus,hollywood-boe-panel
mdss_dsi_boe_4k_90Hz_dsc_video oculus,hollywood-boe-panel
mdss_dsi_boe_4k_120Hz_dsc_video oculus,hollywood-boe-panel
mdss_dsi_jdi_4k_dsc_video oculus,hollywood-jdi-panel
mdss_dsi_jdi_4k_80Hz_dsc_video oculus,hollywood-jdi-panel
mdss_dsi_jdi_4k_90Hz_dsc_video oculus,hollywood-jdi-panel
mdss_dsi_jdi_4k_120Hz_dsc_video oculus,hollywood-jdi-panel"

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

# A line for the app. A failed write means that the app is gone: the root tool's daemon may hand its shell an ignored
# SIGPIPE, which no trap can catch, so the write's own result counts too.
emit() { echo "$1" 2>/dev/null || app_gone; }
say() { emit "OQVR_LAUNCH $1 $2 $3"; }
fact() { emit "OQVR_FACT $1 $2"; }
mark() { up=; read -r up _ < /proc/uptime 2>/dev/null; emit "OQVR_MARK $1 ${up:-?}"; }
# CMD... with at most SECS seconds to finish (status 124 when it did not); without a timeout command, no limit.
HAVE_TIMEOUT=
command -v timeout > /dev/null 2>&1 && HAVE_TIMEOUT=1
bounded() {
	secs=$1
	shift
	if [ -n "$HAVE_TIMEOUT" ]; then timeout "$secs" "$@"; else "$@"; fi
}
# A bounded wait: CMD... looked at every 0.1 s until it succeeds (0), or 1 once SECS seconds have passed on the boot
# clock (/proc/uptime) since the wait began. A sleep that returns at once still ends it after 10 * SECS looks, an
# unreadable clock at the first miss: both only end the wait sooner.
wait_for() {
	lim=$1
	shift
	t0=
	read -r t0 _ < /proc/uptime 2>/dev/null
	n=0
	until "$@"; do
		n=$((n + 1))
		[ $n -le $((lim * 10)) ] || return 1
		awk -v t="${t0:-0}" -v l="$lim" '{ exit !(t + 0 > 0 && $1 - t < l) }' /proc/uptime 2>/dev/null || return 1
		sleep 0.1
	done
}
CHANGED=                     # something of Android's may be changed: a stop undoes it
IN_STAGE=                    # files may be staged: a stop removes them
MY_MARK=                     # this step's mark, while it has one
STAGE_MADE=                  # this step made the staging directory
AUTOMATION_OFF=
DISPLAY_SLEPT=
WIFI_WAS_ON=0
WIFI_KEEP=                   # Wi-Fi stays off, whatever the record says (cleanup wifi-keep)
SVC_RECORDED=                # the services' record is in SVC_RUN (this process made or read it)
SVC_RUN=                     # the services to start again: those running before the quiesce stopped them
NOT_BACK=                    # what the undo could not put back, in words
not_back() { NOT_BACK="${NOT_BACK:+$NOT_BACK, }$1"; }
nogo() {
	say stop "$1" "$2"
	finish
	emit "OQVR_LAUNCH_END 1"
	exit 1
}
# The end of a step that did not get through: what it changed undone and its mark given back. A signal or the app's
# leaving no longer interrupts it; the signals are caught, not ignored, because the commands run here would inherit
# an ignored one, and `timeout` ends them with TERM.
GONE=
finish() {
	GONE=1
	trap : PIPE HUP INT TERM
	marked=$MY_MARK
	# Without a mark (not made yet, or given back already) only if no other step is at work.
	if [ -n "$CHANGED" ] && [ -z "$MY_MARK" ] && ! alone; then
		CHANGED=
		not_back "what this launch changed (another step, process $RUN_PID, is at work)"
	fi
	if [ -n "$CHANGED" ]; then
		undo
	elif [ -n "$IN_STAGE" ]; then
		remove_staged
	fi
	leave_stage
	if [ -n "$CHANGED" ]; then
		stays=$(remains)
		if [ -z "$NOT_BACK" ] && [ -n "$stays" ]; then
			say warn undo "not removed: $stays(under $T)"
			not_back "files under $T (${stays% })"
		fi
		[ -n "$NOT_BACK" ] || say info undo "staged files removed, wake lock dropped"
	elif [ -n "$marked" ] && { recorded "$SVC_FILE" || recorded "$WIFI_FILE"; }; then
		not_back "what an earlier launch changed"
	fi
	[ -z "$NOT_BACK" ] || fact undo_left "$NOT_BACK"
}
# The app went away part-way (or the step was told to end): undone like a stop, with no one left to tell. GONE keeps
# the undo's own lines from coming back here.
app_gone() {
	[ -z "$GONE" ] || return 0
	GONE=1
	trap : PIPE HUP INT TERM
	finish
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
	ADDON=$(plan_get addon)
	VOLUME_MIN=
	if grep -q '^volume_required' "$WORK/plan"; then
		VOLUME_MIN=$(plan_get volume_required)
		case $VOLUME_MIN in '' | *[!0-9]*) nogo plan "volume_required is not a number of MiB" ;; esac
		[ "${VOLUME:-0}" = 1 ] || nogo plan "volume_required without volume 1"
	fi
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
# The first 12 hex digits of a sha256 for a message, or "none".
short12() { case $1 in ????????????*) echo "${1%"${1#????????????}"}" ;; *) echo none ;; esac; }
size_of() { stat -c %s "$1" 2>/dev/null; }
# The add-on image's facts the loader accepts: inode 1 to 2^29-1, size 4 KiB to 2 GiB, sha256 64 lowercase hex digits
addon_facts_ok() {
	case "$1" in '' | *[!0-9]*) return 1 ;; esac
	case "$2" in '' | *[!0-9]*) return 1 ;; esac
	case "$3" in *[!0-9a-f]*) return 1 ;; esac
	[ ${#3} -eq 64 ] || return 1
	awk -v i="$1" -v s="$2" 'BEGIN { exit !(i > 0 && i < 536870912 && s >= 4096 && s <= 2147483648) }'
}
# The volume facts the loader and Linux accept (volume/volume.h): inode 1 to 2^29-1, size a multiple of 2 MiB from
# 64 MiB to 48 GiB (awk: the shell's arithmetic may be 32-bit), nonce 32 lowercase hex digits
volume_facts_ok() {
	case "$1" in '' | *[!0-9]*) return 1 ;; esac
	case "$2" in '' | *[!0-9]*) return 1 ;; esac
	case "$3" in *[!0-9a-f]*) return 1 ;; esac
	[ ${#3} -eq 32 ] || return 1
	awk -v i="$1" -v s="$2" 'BEGIN { exit !(i > 0 && i < 536870912 && s >= 67108864 && s <= 51539607552 && s % 2097152 == 0) }'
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
		STAGE_MADE=1
		mkdir -m 700 "$STAGE_DIR" 2>/dev/null || [ -d "$STAGE_DIR" ] || nogo stagedir "cannot make $T/$SD_NAME"
	fi
	cd "$STAGE_DIR" 2>/dev/null || nogo stagedir "cannot enter $T/$SD_NAME"
	[ "$(pwd -P)" = "$TTP/$SD_NAME" ] || { cd /; nogo stagedir "$T/$SD_NAME moved while it was entered"; }
	[ "$(stat -c '%u %a' . 2>/dev/null)" = "$OWNER 700" ] ||
		{ cd /; nogo stagedir "$T/$SD_NAME is not root's 0700 directory: remove it and try again"; }
	make_mark || nogo stagedir "cannot write $T/$SD_NAME/$MY_MARK (is the storage full?)"
	if other_run; then
		leave_stage
		busy
	fi
	sweep_marks
}
# Into the staging directory if it is there and still root's 0700 directory at its place (in a subshell: only to look
# or to remove something).
enter_ours() {
	[ ! -L "$STAGE_DIR" ] && cd "$STAGE_DIR" 2>/dev/null && [ "$(pwd -P)" = "$TTP/$SD_NAME" ] &&
		[ "$(stat -c '%u %a' . 2>/dev/null)" = "$OWNER 700" ]
}
# Whether a record is there, and its removal.
recorded() { (enter_ours && [ -f "./$1" ] && [ ! -L "./$1" ]); }
drop_record() { (enter_ours && rm -f "./$1" "./$1.tmp"); }

# --- one step at a time ----------------------------------------------------------------------------------------
# Each step first makes its own mark, then looks for others: of two that start together at least one sees the other,
# and at worst both stop. The mark's name holds all there is to know (this boot, the process, its start time), so a
# leftover of a process that is gone, or of an earlier boot, is never taken for a running step.
start_of() { sed 's/^.*) //' "/proc/$1/stat" 2>/dev/null | awk '$1 !~ /[ZX]/ { print $20 }'; }
boot_tag() {
	tag=$(boot_id | tr -cd '0-9a-f' | head -c 12)
	echo "${tag:-none}"
}
make_mark() {
	MY_MARK=$RUN_MARK.$(boot_tag).$$.$(start_of $$)
	# writes: this step's mark, an empty file in root's staging directory (removed when the step ends)
	(set -C; : > "./$MY_MARK") 2>/dev/null
}
# Whether another step still runs (RUN_PID, its process id). Reads only.
other_run() {
	RUN_PID=
	btag=$(boot_tag)
	for rf in "$STAGE_DIR/$RUN_MARK.$btag".*; do
		rf=${rf##*/}
		[ "$rf" != "$MY_MARK" ] || continue
		rf=${rf#"$RUN_MARK.$btag."}
		case $rf in *[!0-9.]* | .* | *. | *.*.*) continue ;; esac
		if [ "$(start_of "${rf%.*}")" = "${rf#*.}" ]; then
			RUN_PID=${rf%.*}
			return 0
		fi
	done
	return 1
}
# The marks of processes that are gone (the current directory is the staging directory; no other step runs).
sweep_marks() {
	for rf in "./$RUN_MARK"*; do
		[ "$rf" = "./$MY_MARK" ] || rm -f "$rf"
	done
}
# cleanup's turn: marked, and no other step running. A directory that is not root's has no step in it (enter_stage
# refuses it), and on a full storage the clean-up goes on without a mark.
alone() {
	# writes: root's staging directory (0700), for the mark
	[ -e "$STAGE_DIR" ] || [ -L "$STAGE_DIR" ] || mkdir -m 700 "$STAGE_DIR" 2>/dev/null
	enter_ours || { cd /; return 0; }
	other_run && return 1
	make_mark
	if other_run; then
		leave_stage
		return 1
	fi
	sweep_marks
}
busy() {
	say stop busy "another launch step (process $RUN_PID) is still running: wait until it ends, then try again"
	emit "OQVR_LAUNCH_END 1"
	exit 1
}
# The step's last act: its mark removed, and the staging directory with it when nothing is left there.
leave_stage() {
	[ -n "$MY_MARK$STAGE_MADE" ] || return 0
	cd / 2>/dev/null
	(enter_ours && { [ -z "$MY_MARK" ] || rm -f "./$MY_MARK"; }) && rmdir "$STAGE_DIR" 2>/dev/null
	MY_MARK=
	STAGE_MADE=
}

# Files a launch keeps under /data/local/tmp itself, and in the staging directory (the current directory).
remove_published() { for f in $PUBLISHED $LEGACY; do rm -f "${TT:?}/$f" "${TT:?}/$f.tmp" 2>/dev/null; done; }
remove_stage_files() {
	for f in $STAGE_FILES; do rm -f "./$f" "./$f.tmp"; done
	rm -f "./$SVC_FILE.tmp"
}

# Every staged file removed (also the names earlier versions used), from the staging directory only if it is still
# root's 0700 directory at its place (a link there is removed, never followed). The records and the mark stay.
remove_staged() {
	cd / 2>/dev/null
	IN_STAGE=
	remove_published
	if [ -L "$STAGE_DIR" ]; then
		rm -f "${STAGE_DIR:?}"
	else
		(enter_ours && remove_stage_files)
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
	[ -z "$want" ] || [ "$want" = "$sha" ] ||
		nogo copy "$asset: its sha256 in entries.txt is not the loader map's ($(short12 "$sha"), the map $(short12 "$want"))"
	rm -f "./$dest" "./$dest.tmp"
	# writes: a boot file in root's staging directory (0600; removed by cleanup)
	apk_range "$off" "$len" > "./$dest.tmp" || nogo copy "$asset: the copy out of the APK failed"
	got=$(sha_of "./$dest.tmp")
	[ "$got" = "$sha" ] ||
		{ rm -f "./$dest.tmp"; nogo copy "$asset: sha256 differs from entries.txt ($(short12 "$got"), entries.txt $(short12 "$sha"))"; }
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
		[ "$(sha_of "$TT/$1")" = "$2" ] ||
		nogo stage "$T/$1 changed after it was staged (owner and mode $(stat -c '%u %a' "$TT/$1" 2>/dev/null || echo none), sha256 $(short12 "$(sha_of "$TT/$1")"), staged $OWNER 600 $(short12 "$2"))"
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
	got=$(apk_range "$off" "$len" | sha256sum | { read -r s _; echo "$s"; })
	[ "$got" = "$sha" ] ||
		nogo loader "the loader map differs from entries.txt ($(short12 "$got"), entries.txt $(short12 "$sha"))"
	LMAP=$(apk_range "$off" "$len")
	REL=$(uname -r)
	PVSHA=$(sha_of "$R/proc/version")
	# With no kernel row for this release: `ANY` and every loader, the newest group (the last in the map) first.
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
			used[kg[i]] = 1; n++; out = out row(kg[i]) }
		if (!n) { out = "ANY"
			for (i = nk; i >= 1; i--) if (!(kg[i] in used)) { used[kg[i]] = 1; out = out row(kg[i]) } }
		print out }
	function row(g) { return " " g " " asset[g] " " gsha[g] " " hasset[g, "ion_secmap"] " " hsha[g, "ion_secmap"] \
		" " hasset[g, "marker_read"] " " hsha[g, "marker_read"] }')
	set -- $LOADERS
	KNOWN=1
	[ "${1:-}" != ANY ] || KNOWN=
	[ "${1:-}" = OK ] || [ "${1:-}" = ANY ] || nogo loader "the loader map is malformed (${2:-?} ${3:-} ${4:-} ${5:-} ${6:-})"
	shift
	fact kernel_version_sha256 "${PVSHA:--}"
	[ $# -gt 0 ] || nogo loader "this app carries no loader: it cannot launch"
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
	if [ -n "$KNOWN" ]; then
		say ok loader "kernel $REL: loader${groups}"
	else
		say warn loader "kernel $REL is new to this app: every loader is tried (${groups# }), and one is used only if it proves that it fits"
	fi
}

# Whether the loader KO has the parameter NAME of TYPE. The kernel ignores a parameter a module does not have, so
# nothing that matters is passed to a loader without asking this first.
loader_has() { tr '\0' '\n' < "$1" 2>/dev/null | grep -q "^parmtype=$2:$3\$"; }

# The kernel log from here on: log_mark keeps the time stamp of its last line, and log_since prints the later lines. It
# returns 1 when the log's oldest line is a later one too: the log wrapped, so a line that is missing says nothing.
log_mark() { LOG_MARK=$(dmesg 2>/dev/null | sed -n 's/^\[ *\([0-9]*\.[0-9]*\).*/\1/p' | tail -n 1); }
log_since() {
	dmesg 2>/dev/null | awk -v mark="${LOG_MARK:--1}" '
		match($0, /^\[ *[0-9]+\.[0-9]+/) { t = substr($0, 2, RLENGTH - 1) + 0; if (!n++) first = t }
		n && t > mark + 0 { print }
		END { exit !(n && (mark < 0 || first <= mark + 0)) }'
}

# The loader KO (in the staging directory) in its self-check mode, with the jump's own parameters (and any more given
# after its sha256 SHA). Passes when the insmod fails (the module never stays) and the loader's "selfcheck returned"
# line since then says 0. A kernel that refuses the module (another kernel group's symbol versions) logs no such line: a
# fail, unless the log wrapped in between, which tells neither (SC_AGAIN). The file's sha256 is checked right before the insmod.
selfcheck() {
	ko=$1 kosha=$2
	shift 2
	SC_WHY= SC_VOL= SC_AGAIN=
	# Without the self-check mode the full line would run the loader for real.
	loader_has "$ko" selfcheck_only bool ||
		{ SC_WHY="the loader has no self-check mode"; return 1; }
	[ -e "$R/sys/module/quest_kexec" ] && { SC_WHY="a loader is already loaded"; SC_AGAIN=1; return 1; }
	sha_is "$ko" "$kosha" || { SC_WHY="the loader changed since it was copied"; SC_AGAIN=1; return 1; }
	log_mark
	# runs: the loader in its self-check mode; it returns an error with nothing staged or changed
	insmod "$ko" image=$T/qkx-Image initrd=$T/qkx-initramfs dtb=$T/qkx-boot.dtb $PARAMS handoff=1 \
		apk_package=$PKG apk="$APK" apk_ino="$INO" apk_size="$SIZE" apk_manifest=$T/qkx-manifest.json "$@" \
		selfcheck_only=1 > /dev/null 2>&1
	rc=$?
	if [ -e "$R/sys/module/quest_kexec" ]; then
		rmmod quest_kexec > /dev/null 2>&1
		SC_WHY="the loader stayed loaded" SC_AGAIN=1
		return 1
	fi
	log=$(log_since)
	kept=$?
	lines=$(echo "$log" | grep 'quest_kexec: selfcheck')
	verdict=$(echo "$lines" | grep 'quest_kexec: selfcheck: release ' | tail -n 1 | sed 's/^.*quest_kexec: selfcheck: //')
	last=$(echo "$lines" | grep 'quest_kexec: selfcheck returned ' | tail -n 1 | sed 's/^.*quest_kexec: selfcheck returned //')
	ref=$(echo "$log" | refusal 0)
	if [ "$rc" = 0 ]; then
		SC_WHY="insmod succeeded"
	elif [ -z "$last" ] && [ "$kept" != 0 ]; then
		SC_WHY="the kernel log wrapped while the loader ran, its result is lost (insmod rc $rc)" SC_AGAIN=1
	elif [ -z "$last" ]; then
		SC_WHY="the kernel refused this loader (insmod rc $rc): it is built for another kernel"
	elif [ "$last" != 0 ] && loader_refused_volume "$log"; then
		SC_VOL=1
		SC_WHY="the loader refused the volume ($VREF)"
	elif [ "$last" != 0 ]; then
		SC_WHY="the loader refused this kernel (self-check $last${ref:+: $ref}${verdict:+; $verdict})"
	else
		fact selfcheck "${verdict:-passed}"
		return 0
	fi
	return 1
}

# The last `selfcheck: refused: WHY` (what was measured, what is expected) of the newest self-check in the kernel log on
# stdin, after its first N `selfcheck returned` lines.
refusal() {
	awk -v n="$1" '/quest_kexec: selfcheck returned / { c++ }
		/quest_kexec: selfcheck: Linux version / { r = "" }
		c == n + 0 && sub(/^.*quest_kexec: selfcheck: refused: /, "") { r = $0 }
		END { print r }'
}

# The loader's own word on a volume it was told to insist on, in the log LOG of its run: `quest_kexec: volume refused:
# WHY (ERRNO)`. 0 with WHY in VREF when it is there.
loader_refused_volume() {
	VREF=$(echo "$1" | sed -n 's/^.*quest_kexec: volume refused: //p' | tail -n 1)
	[ -n "$VREF" ]
}

# The chosen group's files: LOADER_GROUP, LOADER_SHA, IS_ASSET, IS_SHA (ion_secmap), MR_ASSET, MR_SHA (marker_read).
pick() { LOADER_GROUP=$1 LOADER_SHA=$3 IS_ASSET=$4 IS_SHA=$5 MR_ASSET=$6 MR_SHA=$7; }

# prepare: the map's loaders for this kernel, each copied out of the APK into the staging directory and
# self-checked; the first that passes becomes qkx.ko, and its group's helpers are copied next to it (ion_secmap.ko,
# qkx_marker.ko), each checked against the map. Nothing else has changed yet; a stop removes the copies.
probe_loaders() {
	again=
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
		[ -z "$SC_AGAIN" ] || again=$SC_WHY
		rm -f ./qkx-probe.ko
		shift 7
	done
	[ -z "$again" ] || selfcheck_again "$again"
	nogo selfcheck "no loader in this app passed its self-check on kernel $REL (the last: $SC_WHY): $UNSUPPORTED. Nothing was changed"
}

# A self-check that says nothing about this Quest OS build: a restart clears what stood in its way.
selfcheck_again() { nogo restart "the loader's self-check gave no result ($1): restart the headset, then try again"; }

# jump: the staged qkx.ko must be one of the map's loaders for this kernel; its group's helpers come with it.
staged_loader() {
	s=$(sha_of ./qkx.ko)
	set -- $LOADERS
	while [ $# -ge 7 ]; do
		[ -n "$s" ] && [ "$s" = "$3" ] && { pick "$@"; return 0; }
		shift 7
	done
	nogo stage "qkx.ko ($(short12 "$s")) is not a loader for kernel $REL: run prepare again"
}

# --- checks -----------------------------------------------------------------------------------------------------
check_root() {
	[ "$(id -u 2>/dev/null)" = 0 ] || nogo root "not running as root (a working su is needed)"
	say ok root "uid 0"
}

check_android() {
	[ "$(getprop sys.boot_completed)" = 1 ] || nogo android "Android has not finished starting; wait and try again"
	bounded 20 vdc checkpoint needsCheckpoint > /dev/null 2>&1
	rc=$?
	[ "$rc" != 124 ] || nogo android "Android's storage service did not answer within 20 s: restart Android once and try again"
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
	case ${cap:-x}${tmp:-x} in *[!0-9-]*) nogo battery "battery level (${cap:-nothing}) or temperature (${tmp:-nothing}) unreadable (limits $MIN_LEVEL %, $MAX_TEMP in 0.1 C; $b)" ;; esac
	fact battery "$cap% $tmp"
	[ "$cap" -ge "$MIN_LEVEL" ] || nogo battery "battery $cap %: charge to at least $MIN_LEVEL % first"
	[ "$tmp" -le "$MAX_TEMP" ] || nogo battery "battery temperature $tmp (0.1 C) is above 42.0 C: let the headset cool"
	# The pack gauge: an unreadable capacity or voltage is a stop (the floor cannot be shown to hold).
	gcap=
	guv=
	read -r gcap < "$R$GAUGE/capacity" 2>/dev/null
	read -r guv < "$R$GAUGE/voltage_now" 2>/dev/null
	gmv=
	case ${guv:-x} in *[!0-9]*) ;; *) gmv=$(awk -v u="$guv" 'BEGIN { printf "%d", u / 1000 }') ;; esac
	case ${gcap:-x} in *[!0-9]*) gcap= ;; esac
	gnow="pack gauge ${gcap:-unreadable} %, ${gmv:-unreadable} mV (limits $GAUGE_MIN_PCT %, $GAUGE_MIN_MV mV; $GAUGE)"
	fact gauge "${gcap:-?}% ${gmv:-?}mV"
	[ -n "$gcap" ] && [ -n "$gmv" ] || nogo battery "$gnow: capacity or voltage unreadable"
	[ "$gcap" -ge "$GAUGE_MIN_PCT" ] || nogo battery "$gnow: capacity under $GAUGE_MIN_PCT %, charge first"
	[ "$gmv" -ge "$GAUGE_MIN_MV" ] || nogo battery "$gnow: voltage under $GAUGE_MIN_MV mV, charge first"
	say ok battery "$cap %, $tmp (0.1 C); $gnow"
}

# The loader's window must be plain System RAM (top-level /proc/iomem lines): an overlap with a reserved or secure
# region resets the device.
check_iomem() {
	gap=$(awk -v lo="$WIN_LO" -v hi="$WIN_HI" '
	function hex(s,   i, c, v) { v = 0; s = tolower(s)
		for (i = 1; i <= length(s); i++) { c = index("0123456789abcdef", substr(s, i, 1)); if (!c) return -1; v = v * 16 + c - 1 }
		return v }
	/^[0-9a-fA-F]+-[0-9a-fA-F]+ : System RAM$/ { split($1, r, "-"); n++; a[n] = hex(r[1]); b[n] = hex(r[2]) }
	END { cur = hex(lo); end = hex(hi); moved = 1
		while (cur < end && moved) { moved = 0
			for (i = 1; i <= n; i++) if (a[i] <= cur && b[i] >= cur) { cur = b[i] + 1; moved = 1 } }
		if (cur < end) { v = cur; h = ""
			do { d = v % 16; h = substr("0123456789abcdef", d + 1, 1) h; v = (v - d) / 16 } while (v > 0)
			print h }
		exit (cur >= end) ? 0 : 1 }' "$R/proc/iomem") ||
		nogo iomem "0x$WIN_LO-0x$WIN_HI is not plain System RAM on this build (first address outside it: 0x$gap): a launch would reset the headset"
	say ok iomem "0x$WIN_LO-0x$WIN_HI is System RAM"
}

# The installed APK is the one the app runs from: one base.apk, a plain f2fs install, not incremental; its inode fits
# the handoff's IV scheme. Its sha256 goes into the manifest.
check_apk() {
	paths=$(bounded 20 pm path "$PKG" 2>/dev/null | tr -d '\r' | sed -n 's/^package://p')
	[ "$(echo "$paths" | grep -c .)" = 1 ] || nogo apk "pm path gives no single file (split APKs are not supported)"
	APK=$paths
	echo "$APK" | grep -Eqx "/data/app/~~[A-Za-z0-9_=-]+/$(echo "$PKG" | sed 's/\./\\./g')-[A-Za-z0-9_=-]+/base\.apk" ||
		nogo apk "unexpected install path $APK"
	[ -z "$PLAN_APK" ] || [ "$PLAN_APK" = "$APK" ] || nogo apk "the app runs from $PLAN_APK but pm path says $APK"
	[ "$(stat -f -c %T "$R${APK%/*}" 2>/dev/null)" = f2fs ] || nogo apk "the APK is not on f2fs (adopted storage?)"
	# An answer cut short proves nothing: `timeout`'s status, dumpsys's own limit (named in its output, status 0), or no
	# entry for this app at all.
	pinfo=$(bounded 20 dumpsys package "$PKG" 2>/dev/null)
	rc=$?
	case $rc$pinfo in
	*isIncremental=true*) nogo apk "installed incrementally: reinstall with adb install --no-incremental" ;;
	0*"DUMP TIMEOUT"*) rc=124 ;;
	0*versionCode=*) ;;
	*) [ "$rc" != 0 ] || rc="0, no entry for this app" ;;
	esac
	[ "$rc" = 0 ] ||
		nogo android "Android's package service did not answer whether the app is installed incrementally (dumpsys $rc): wait a little, or restart Android, and try again"
	case $pinfo in *isIncremental=*) ;; *) say warn apk "this Android does not say whether the app is installed incrementally" ;; esac
	set -- $(stat -c '%i %s' "$R$APK" 2>/dev/null)
	INO=${1:-} SIZE=${2:-}
	[ -n "$INO" ] && [ -n "$SIZE" ] || nogo apk "stat failed"
	awk -v i="$INO" 'BEGIN { exit !(i + 0 < 536870912) }' || nogo apk "inode $INO too large for the handoff (limit 2^29-1)"
	APK_SHA=$(sha_of "$R$APK")
	[ -n "$APK_SHA" ] || nogo apk "sha256 failed"
	fact apk "$APK"
	fact apk_ino "$INO"
	fact apk_size "$SIZE"
	fact apk_sha256 "$APK_SHA"
	say ok apk "installed base.apk, $SIZE bytes, inode $INO"
}

wifi_state() { bounded 10 dumpsys wifi 2>/dev/null | grep -m 1 'Wi-Fi is' | sed 's/.*Wi-Fi is //'; }

check_platform() {
	for d in a600000.dwc3 8c0000.qcom,qupv3_2_geni_se; do
		[ -e "$R/sys/bus/platform/devices/$d" ] || say warn platform "$d not found: the loader will refuse the launch safely"
	done
	fact wifi "$(wifi_state)"
	check_model
	check_panel
}

# The headset's model: the board's name in the device tree its boot loader chose ("Hollywood (DVT)" and the like on a
# Quest 2; a Quest Pro, which has the same SoC and passes the loader's SoC check, says "Seacliff (...)"). Linux comes up
# with the Quest 2's device tree, whose regulator, panel and charger values are wrong for any other board: another name
# is a stop. Where the tree names no board (nothing, or only the SoC), Android's own device name decides.
check_model() {
	tree=$(tr -d '\0' < "$R$MODEL" 2>/dev/null | head -c 64)
	dev=$(getprop ro.product.device | head -c 64)
	fact model "${tree:-unreadable}, ${dev:-unknown}"
	found="read: ${tree:-nothing} in $MODEL, ${dev:-nothing} in ro.product.device; accepted: Hollywood..., hollywood"
	case $tree in
	Hollywood*) say ok model "$tree" ;;
	'' | Qualcomm*)
		[ "$dev" = hollywood ] || nogo model "this headset is not a Quest 2 ($found): Linux has no device tree for it"
		say warn model "the device tree does not name the board; Android says it is a Quest 2 ($found)"
		;;
	*) nogo model "this headset is not a Quest 2 ($found): Linux has no device tree for it" ;;
	esac
}

# A storage chip that answers Linux only after its power was off for a moment, by its name in Android: the app then puts
# the power cycle into this launch's device tree. Every other headset's device tree stays as it is.
check_storage() {
	case " $1 " in *" HN8T05BZGKX015 "*) fact storage_power_cycle 1 ;; esac
}

# The display panel the boot loader found (its name on Android's command line) and the board revision. Linux's driver
# sends each panel in PANELS its own start-up registers, chosen by the compatible in the device tree, which the app puts
# there from the fact panel_dt. Any other panel is a stop, another version of Sharp's and one without a name included: it
# would be sent registers that are not its own.
# Of the command line only these two values are printed: it also has the serial number.
check_panel() {
	panel=
	board=
	praw="no msm_drm.dsi_display0="
	for w in $(cat "$R/proc/cmdline" 2>/dev/null); do
		case $w in
		msm_drm.dsi_display0=*) praw=$w panel=${w#*=} panel=${panel%%:*} panel=${panel#qcom,} ;;
		androidboot.hardware.revision=*) board=${w#*=} ;;
		esac
	done
	fact panel "${panel:-unknown}"
	# For the report: what differs between headsets (the storage part, the battery profile Android chose)
	part=$(cat "$R/sys/block/sda/device/vendor" "$R/sys/block/sda/device/model" "$R/sys/block/sda/device/rev" 2>/dev/null | tr -s ' \n' ' ')
	pack=$(sed -n 's/^POWER_SUPPLY_BATTERY_TYPE=//p' "$R/sys/class/power_supply/bms/uevent" 2>/dev/null | head -c 128)
	qos=$(getprop ro.build.version.incremental | head -c 64)
	check_storage "$part"
	say info headset "board ${board:-unknown}, panel ${panel:-unknown}, storage ${part:-unknown}, battery profile ${pack:-unknown}, Quest OS ${qos:-unknown}"
	PANEL_DT=$(panel_compatible "$panel")
	[ -n "$PANEL_DT" ] || nogo panel "Linux has no driver for this headset's display panel: ${panel:-no name} (read: $praw in /proc/cmdline; accepted: $(echo "$PANELS" | sed 's/ .*//' | tr '\n' ' ' | sed 's/ $//'); board ${board:-unknown}, Quest OS ${qos:-unknown}). $UNSUPPORTED_PANEL"
	fact panel_dt "$PANEL_DT"
	say ok panel "$panel"
}

# The compatible for the panel the boot loader calls NAME; nothing for one that is not in PANELS.
panel_compatible() {
	echo "$PANELS" | while read -r pat dt; do
		case $1 in $pat) echo "$dt" ;; esac
	done
}

# The panel compatibles in the device tree FILE, one a line. The driver takes no panel without one of these strings, so a
# file whose only one is this headset's panel's cannot make Linux send it another panel's registers. (The kernel compares
# them without regard to case.)
panel_strings() { tr -c 'A-Za-z0-9,-' '\n' < "$1" | grep -oiE 'oculus,hollywood-([a-z0-9-]+-)?panel'; }

# The fixed reserved-memory regions of the running Android's device tree (a reg, status okay) against the launch
# device tree's (<work>/reserved.txt, `r BASE SIZE NAME [no-map]`, made by the app from the APK's boot.dtb): a region Android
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
	$1 == "r" && NF >= 4 { no++; ob[no] = hex($2); oe[no] = hex($2) + hex($3); next }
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

# Linux keeps its dump record and console inside Android's first pstore dump record, away from its header, where
# Android neither shows nor overwrites them. A first dump record Android still holds (dmesg-ramoops-0) or one an oops
# wrote this boot (taint D; the first dump goes there) has a header that covers that space: after the return Android would show the record with
# Linux's text in it, to its crash reporter too. Information only (Android's crash reporter normally removes its
# records); reads only.
check_pstore() {
	held=
	for f in "$R"/sys/fs/pstore/dmesg-ramoops-0*; do
		[ -e "$f" ] && held="$held ${f##*/}"
	done
	t=$(head -c 24 "$R/proc/sys/kernel/tainted" 2>/dev/null)
	case $t in '' | *[!0-9]*) t=0 ;; esac
	oops=$(awk -v t="$t" 'BEGIN { print int(t / 128) % 2 }')
	fact pstore_dump "${held# }${held:+ }oops=$oops"
	if [ -n "$held" ] || [ "$oops" = 1 ]; then
		say warn pstore "Android holds a kernel crash record (${held# }${held:+; }oops this boot: $oops): after the return Linux's console could show in it; restart Android first (its crash reporter usually removes the record)"
	fi
}

# Room on /data for the launch's own files: the kernel, the initramfs twice (its copy, then the one with the settings),
# the user's files at their limit, and SPACE_SPARE. Reads only. Free space that cannot be read is no stop: every copy
# is checked against its sha256.
check_space() {
	set -- $(entry oqvr/boot/kernel.img)
	klen=${1:-0}
	set -- $(entry oqvr/boot/initramfs.img)
	ilen=${1:-0}
	set -- $(stat -f -c '%a %S' "$R/data" 2>/dev/null)
	case ${1:-x}${2:-x} in *[!0-9]*) return 0 ;; esac
	room=$(awk -v a="$1" -v b="$2" -v k="$klen" -v i="$ilen" -v x="$EXTRA_MAX" -v s="$SPACE_SPARE" 'BEGIN {
		need = k + 2 * i + x + s; printf "%d %d %d", (a * b >= need), a * b / 1048576, need / 1048576 }')
	set -- $room
	[ "${1:-1}" = 1 ] || nogo space "Android's storage has $2 MiB free, a launch needs $3 MiB: free some space"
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

# GIC lines 615 (i2c) and 617 (the syncboss UART), the serial engines that share the QUP2 wrapper's SMMU context
# bank with the syncboss. The loader puts that context bank into bypass at the jump, so a DMA transfer of either
# engine in flight at that moment would reach physical memory untranslated. The jump stops Android's CPUs before the
# bypass, so no new transfer starts after it; what remains is a transfer still running, which only a busy link makes
# likely. The quiesce therefore waits for a short quiet window (no count change for QUP2_QUIET_CS) and stops only
# when none comes within QUP2_WAIT_CS: a link that stays busy.
QUP2_QUIET_CS=10             # a quiet window: no count change across 100 ms (centiseconds of /proc/uptime)
QUP2_WAIT_CS=500             # looked for over at most 5 s
QUP2_POLLS=100               # and at most this many reads, 0.05 s apart (the bound if the sleep returns at once)
qup2_counts() {
	grep -E 'GICv3 (615|617) ' "$R/proc/interrupts" 2>/dev/null |
		awk '{ s = 0; for (i = 2; i <= NF; i++) { if ($i !~ /^[0-9]+$/) break; s += $i } printf "%s=%d ", $1, s }'
}

uptime_cs() { awk '{ printf "%d", $1 * 100 }' /proc/uptime 2>/dev/null; }
cs_s() { echo "$(($1 / 100)).$(($1 % 100 / 10))$(($1 % 10))"; }

# A bounded wait for a quiet window on the QUP2 lines. Sets QUP2_FIRST and QUP2_LAST (the counts read first and
# last), QUP2_CHANGES (how many reads differed from the one before) and QUP2_WAITED (centiseconds since the first
# read). Returns 0 once no count changed for QUP2_QUIET_CS, 1 if that never happened within QUP2_WAIT_CS or
# QUP2_POLLS reads (an unreadable clock never counts as quiet), 2 if the lines are missing.
qup2_quiet() {
	QUP2_FIRST=$(qup2_counts)
	QUP2_LAST=$QUP2_FIRST
	QUP2_CHANGES=0
	QUP2_WAITED=0
	[ -n "$QUP2_FIRST" ] || return 2
	q0=$(uptime_cs)
	[ -n "$q0" ] || return 1
	qs=$q0
	qn=0
	while [ $qn -lt $QUP2_POLLS ]; do
		sleep 0.05
		qn=$((qn + 1))
		qc=$(qup2_counts)
		qt=$(uptime_cs)
		[ -n "$qt" ] || return 1
		QUP2_WAITED=$((qt - q0))
		if [ "$qc" != "$QUP2_LAST" ]; then
			QUP2_CHANGES=$((QUP2_CHANGES + 1))
			QUP2_LAST=$qc
			qs=$qt
		elif [ $((qt - qs)) -ge $QUP2_QUIET_CS ]; then
			return 0
		fi
		[ $QUP2_WAITED -lt $QUP2_WAIT_CS ] || return 1
	done
	return 1
}

# Off for the launch, with the note that it was on made before the change: a restart in the middle must not lose it.
wifi_off() {
	st=$(wifi_state)
	was=1
	case $st in
	enabled | enabling) ;;
	disabled | disabling)
		say ok wifi "Android Wi-Fi is $st"
		return
		;;
	*)
		# Android's Wi-Fi service gave no answer: its setting may still tell (0 and 3: off, 1 and 2: on).
		was=$(bounded 10 settings get global wifi_on 2>/dev/null)
		case $was in 1 | 2) was=1 ;; 0 | 3) was=0 ;; *) was= ;; esac
		say warn wifi "Android does not say whether Wi-Fi is on (state: ${st:-no answer})${was:+; its setting says $was}"
		;;
	esac
	if [ "$WIFI_OFF" != 1 ]; then
		[ "$was" = 0 ] || say warn wifi "Android Wi-Fi is on and the option to turn it off is off"
		return
	fi
	CHANGED=1
	if [ "$was" = 1 ]; then
		# writes: the record that Wi-Fi was on, an empty file in root's staging directory (removed once it is on again)
		(set -C; : > "./$WIFI_FILE") 2>/dev/null || recorded "$WIFI_FILE" ||
			nogo wifi "cannot record in $T/$SD_NAME that Wi-Fi was on"
		WIFI_WAS_ON=1
		fact wifi_was_on 1
	elif [ -z "$was" ]; then
		say warn wifi "if Wi-Fi was on, turn it on yourself after the return"
	fi
	# writes: Android's Wi-Fi setting, off (back on after the return or a failed launch)
	bounded 10 cmd wifi set-wifi-enabled disabled > /dev/null 2>&1 || bounded 10 svc wifi disable > /dev/null 2>&1
	if wait_for 10 wifi_disabled; then
		say ok wifi "Android Wi-Fi turned off"
	else
		say warn wifi "Android Wi-Fi did not turn off within 10 s"
	fi
}
wifi_disabled() { [ "$(wifi_state)" = disabled ]; }
wifi_enabled() { [ "$(wifi_state)" = enabled ]; }

# On again if a launch turned it off (this step, its plan, the app's word or the record), looked at before it counts.
restore_wifi() {
	if [ -n "$WIFI_KEEP" ]; then
		drop_record "$WIFI_FILE"
		return
	fi
	[ "$WIFI_WAS_ON" = 1 ] || recorded "$WIFI_FILE" || return
	# writes: Android's Wi-Fi setting back on
	bounded 10 cmd wifi set-wifi-enabled enabled > /dev/null 2>&1 || bounded 10 svc wifi enable > /dev/null 2>&1
	if wait_for 10 wifi_enabled; then
		drop_record "$WIFI_FILE"
		say info wifi "Android Wi-Fi turned back on"
	else
		st=$(wifi_state)
		say warn wifi "Android Wi-Fi did not come back on (state: ${st:-no answer}): turn it on in Android's settings"
		not_back "Android Wi-Fi (${st:-no answer})"
	fi
}

# The display is awake: its power domain reads enabled, or Android reports itself awake with every screen on (the
# domain's sysfs state can read disabled while the panel shows a picture).
display_awake() {
	[ "$(gdsc)" = enabled ] && return 0
	bounded 10 dumpsys power 2>/dev/null | grep -q 'mWakefulness=Awake' || return 1
	d=$(bounded 10 dumpsys display 2>/dev/null | grep -E 'mScreenState=')
	[ -n "$d" ] && ! echo "$d" | grep -qv 'mScreenState=ON'
}

svc_stopped() { [ "$(getprop "init.svc.$1")" = stopped ]; }

quiesce() {
	if ! display_awake; then
		# writes: the wake key (wakes a sleeping display; does nothing on an awake one)
		bounded 10 input keyevent 224 > /dev/null 2>&1
		wait_for 10 display_awake ||
			nogo display "the display stays off: put the headset on, or cover its proximity sensor, and try again"
	fi
	if [ "$(gdsc)" = enabled ]; then
		say ok display "display power domain on"
	else
		say ok display "display awake (Android awake, screen on; power domain reads $(gdsc))"
	fi

	qup2_quiet
	case $? in
	2) say warn qup2 "the syncboss interrupt lines were not found on this build" ;;
	0) say ok qup2 "syncboss link quiet for $(cs_s $QUP2_QUIET_CS) s after $(cs_s $QUP2_WAITED) s ($QUP2_CHANGES count changes: $QUP2_FIRST-> $QUP2_LAST)" ;;
	*) nogo qup2 "the syncboss link never stayed quiet for $(cs_s $QUP2_QUIET_CS) s in $(cs_s $QUP2_WAITED) s of the $(cs_s $QUP2_WAIT_CS) s allowed ($QUP2_CHANGES count changes: $QUP2_FIRST-> $QUP2_LAST)" ;;
	esac

	CHANGED=1
	record_services
	# writes: stops Android's serial service for the syncboss UART (runtime; started again by the undo if it was
	# running, else back at the next Android start)
	bounded 10 stop vendor.catty-1-0 > /dev/null 2>&1
	st=$(getprop init.svc.vendor.catty-1-0)
	[ "$st" = stopped ] || nogo catty "vendor.catty-1-0 did not stop (state: ${st:-none}, want stopped)"
	pid=$(ls -l "$R"/proc/*/fd 2>/dev/null |
		awk '/\/fd:$/ {d = $0; sub(/\/fd:$/, "", d); sub(/.*\//, "", d)} /ttyHS14/ {print (d == "" ? "?" : d); exit}')
	[ -z "$pid" ] || nogo catty "pid $pid ($(head -c 32 "$R/proc/$pid/comm" 2>/dev/null)) still holds ttyHS14"
	say ok catty "stopped, ttyHS14 free"

	for svc in trackingservice cameraserver; do
		# writes: stops the camera users (runtime; started again by the undo if they were running, else back at the
		# next Android start)
		bounded 10 stop "$svc" > /dev/null 2>&1
		wait_for 5 svc_stopped "$svc"
		st=$(getprop "init.svc.$svc")
		if [ "$st" = stopped ]; then say ok cameras "$svc stopped"; else say warn cameras "$svc is ${st:-unknown}"; fi
	done

	# writes: a wake lock named qkx (runtime) keeps Android out of autosleep while the display is off
	echo qkx > "$R/sys/power/wake_lock"
	grep -qw qkx "$R/sys/power/wake_lock" || nogo wakelock "the qkx wake lock is not held"
	say ok wakelock "held"
}

# Which of the memory areas on stdin (`c NAME 0xSTART-0xEND`, the end not included) are not wholly inside the regions
# LIST (Fdt.reservedList's) keeps out of Linux's reach (no-map): prints how many areas there were, how many are not
# inside, and for the first four of those their name, their place and the nearest such region.
not_kept() {
	{ grep '^r ' "$1"; cat; } | awk '
	function hex(s,   i, c, v) { v = 0; s = tolower(s); sub(/^0x/, "", s)
		for (i = 1; i <= length(s); i++) { c = index("0123456789abcdef", substr(s, i, 1)); if (!c) return -1; v = v * 16 + c - 1 }
		return v }
	function text(v,   h, d) { h = ""
		do { d = v % 16; h = substr("0123456789abcdef", d + 1, 1) h; v = (v - d) / 16 } while (v > 0)
		return "0x" h }
	$1 == "r" && $5 == "no-map" { no++; ob[no] = hex($2); oe[no] = hex($2) + hex($3); on[no] = $4; next }
	$1 == "c" { nc++; split($3, r, "-"); cn[nc] = $2; cb[nc] = hex(r[1]); ce[nc] = hex(r[2]) }
	END { for (i = 1; i <= nc; i++) {
			cur = cb[i]; moved = 1
			while (cur < ce[i] && moved) { moved = 0
				for (k = 1; k <= no; k++) if (ob[k] <= cur && oe[k] > cur) { cur = oe[k]; moved = 1 } }
			if (cur >= ce[i] && ce[i] > cb[i]) continue
			if (++miss > 4) continue
			best = 0
			for (k = 1; k <= no; k++) {
				d = ob[k] >= ce[i] ? ob[k] - ce[i] : cb[i] >= oe[k] ? cb[i] - oe[k] : 0
				if (!best || d < bd) { best = k; bd = d } }
			out = out (out == "" ? "" : "; ") cn[i] " at " text(cb[i]) "-" text(ce[i]) ", Linux leaves alone " \
				(best ? text(ob[best]) "-" text(oe[best]) " (" on[best] ")" : "nothing") }
		print nc + 0, miss + 0, out }'
}

# The memory pools whose places Android's kernel chose at this boot (their device tree nodes have a size and no
# address), as ion_secmap listed them: the audio, compute and Wi-Fi processors, the secure display and the trusted apps
# go on using them after the jump, so each must lie in what the launch device tree LIST keeps out of Linux's reach.
check_pools() {
	[ -f "$1" ] && [ "$(head -n 1 "$1")" = "oqvr-reserved 1" ] ||
		nogo pools "no list of the launch device tree's reserved regions ($1): Android's memory pools cannot be compared with it"
	set -- "$1" $(echo "$POOLS" | not_kept "$1")
	total=${2:-?} miss=${3:-all}
	shift 3 2>/dev/null
	fact pools "android $total, outside $miss${1:+: $*}"
	[ "$miss" = 0 ] ||
		nogo pools "Android placed $miss of its $total memory pools where Linux would use the memory ($*): $UNSUPPORTED"
	say ok pools "Android's $total memory pools all lie in the launch device tree's reserved memory"
}

# The secure ION ranges (RANGES) and Android's memory pools (POOLS): ion_secmap.ko (the chosen group's) prints them between
# `ionsec: begin` and `ionsec: total` and refuses to stay loaded. Only this load's block counts: exactly one new
# `begin` line since the load, a complete block after it; anything else (the kernel refused the module, a log that
# wrapped, a block cut short) is a stop.
list_secure() {
	[ -e "$R/sys/module/ion_secmap" ] && nogo ionsec "ion_secmap is already loaded"
	nb=$(dmesg 2>/dev/null | grep -c 'ionsec: begin')
	nr=$(dmesg 2>/dev/null | grep -c 'ionsec: the self-check refused')
	sha_is ./ion_secmap.ko "$IS_SHA" ||
		nogo ionsec "ion_secmap.ko changed since it was copied ($(short12 "$(sha_of ./ion_secmap.ko)"), the map $(short12 "$IS_SHA"))"
	# runs: ion_secmap lists the secure ranges in the kernel log and refuses to stay loaded
	insmod ./ion_secmap.ko > /dev/null 2>&1
	rc=$?
	if [ -e "$R/sys/module/ion_secmap" ]; then
		rmmod ion_secmap > /dev/null 2>&1
		nogo ionsec "ion_secmap stayed loaded (insmod rc $rc): the secure ranges are unknown"
	fi
	log=$(dmesg 2>/dev/null)
	na=$(echo "$log" | grep -c 'ionsec: begin')
	if [ "$na" != $((nb + 1)) ]; then
		ref=
		[ "$(echo "$log" | grep -c 'ionsec: the self-check refused')" = "$nr" ] ||
			ref=$(echo "$log" | refusal "$(echo "$log" | grep -c 'quest_kexec: selfcheck returned ')")
		nogo ionsec "ion_secmap did not run (insmod rc $rc; ${ref:-the kernel refused it, or the log wrapped}): the secure ranges are unknown"
	fi
	# what the GPU driver counts against what was found, the evidence of a list that is complete or not
	gpu=$(echo "$log" | sed -n 's/^.*ionsec: kgsl secure found /found /p' | tail -n 1)
	ranges=$(echo "$log" | awk '
		function hex(s,   i, v) { v = 0
			for (i = 3; i <= length(s); i++) v = v * 16 + index("0123456789abcdef", substr(s, i, 1)) - 1
			return v }
		/ionsec: begin/ { out = ""; done = 0; sum = 0; next }
		!done && match($0, /ionsec: total [0-9]+ KiB/) { done = 1; kib = substr($0, RSTART + 14, RLENGTH - 18); next }
		!done && match($0, /ionsec: 0x[0-9a-f]+-0x[0-9a-f]+/) {
			r = substr($0, RSTART + 8, RLENGTH - 8); split(r, e, "-"); sum += hex(e[2]) - hex(e[1]); out = out r " " }
		END { if (!done) print "CUT"
			else if (int(sum / 1024) != kib + 0) printf "SUM %d %d\n", sum / 1024, kib
			else print "OK " out }')
	set -- $ranges
	[ "${1:-}" != SUM ] ||
		nogo ionsec "ion_secmap's ranges add up to $2 KiB, its total says $3 KiB: a part of the list is missing"
	[ "${1:-}" = OK ] || {
		ref=$(echo "$log" | awk '/ionsec: begin/ { r = "" } sub(/^.*ionsec: refused: /, "") { r = $0 } END { print r }')
		nogo ionsec "ion_secmap's list is not complete (${ref:-cut short}${gpu:+; secure GPU memory: $gpu}): the secure ranges are unknown. Restart the headset, then try again"
	}
	fact secure_gpu "$gpu"
	# `c NAME START-END` per pool; the count on the closing line shows that none is missing
	POOLS=$(echo "$log" | awk '/ionsec: begin/ { n = 0; want = "no"; next }
		match($0, /ionsec: pools [0-9]+/) { want = substr($0, RSTART + 14, RLENGTH - 14); next }
		match($0, /ionsec: pool [^ ]+ 0x[0-9a-f]+-0x[0-9a-f]+/) { p[++n] = substr($0, RSTART + 13, RLENGTH - 13) }
		END { print "pools", n + 0, want; for (i = 1; i <= n; i++) print "c", p[i] }')
	set -- "$ranges" $(echo "$POOLS" | head -n 1)
	[ "$3" = "$4" ] || nogo pools "ion_secmap listed $3 memory pools, its count says $4: where Android placed them is unknown"
	POOLS=$(echo "$POOLS" | grep '^c ')
	set -- $ranges
	shift
	[ $# -gt 0 ] || nogo ionsec "ion_secmap returned no ranges: the jump could touch secure memory"
	RANGES=$*
}

# The secure ranges (RANGES) that are where Linux itself goes, one a line: a range whose 2 MiB blocks touch the loader's
# window or a region that Linux's own list LIST has reserved for its use (not no-map). The app cannot keep Linux away from
# such a range (Fdt.joinBlocks has the same rule and looks again).
ranges_in_the_way() {
	{ grep '^r ' "$1" 2>/dev/null; for r in $RANGES; do echo "c $r"; done; } | awk -v lo="$WIN_LO" -v hi="$WIN_HI" '
	function hex(s,   i, v) { v = 0; s = tolower(s); sub(/^0x/, "", s)
		for (i = 1; i <= length(s); i++) v = v * 16 + index("0123456789abcdef", substr(s, i, 1)) - 1
		return v }
	BEGIN { M = 2097152; n = 1; b[1] = hex(lo); e[1] = hex(hi) }
	$1 == "r" && $5 != "no-map" { n++; b[n] = hex($2); e[n] = b[n] + hex($3); next }
	$1 == "c" { split($2, p, "-"); x = hex(p[1]); y = hex(p[2]); x -= x % M; if (y % M) y += M - y % M
		for (k = 1; k <= n; k++) if (x < e[k] && b[k] < y) { print $2; next } }'
}

# For the report: the ranges $1 (one a line), at most 16, each with whose memory it is, from the kernel log that
# list_secure read (log). ion_secmap names a buffer (its heap, flags and size) before that buffer's ranges, and prints a
# range only when the next one begins, so a range belongs to the buffer named when the one before it was printed. What
# comes after all of a buffer has no name there: a page kept for reuse, or the GPU driver's.
range_owners() {
	echo "$log" | awk -v want="$(echo "$1" | tr '\n' ' ')" '
	function hex(s,   i, v) { v = 0
		for (i = 3; i <= length(s); i++) v = v * 16 + index("0123456789abcdef", substr(s, i, 1)) - 1
		return v }
	BEGIN { n = split(want, w, " "); for (i = 1; i <= n; i++) blocked[w[i]] = 1 }
	/ionsec: begin/ { id = 0; left = 0; name = ""; run = 0; rname = ""; rleft = 0; started = 0; c = 0; out = ""; next }
	match($0, /ionsec: (buffer|deferred) heap=.* size=[0-9]+/) {
		s = substr($0, RSTART + 8, RLENGTH - 8); id++; name = s; sub(/ size=.*/, "", name); sub(/.* size=/, "", s); left = s + 0
		if (!started) { run = id; rname = name; rleft = left; started = 1 }
		next }
	match($0, /ionsec: smmu [^ ]+ [^ ]+ ias=/) {
		id++; name = substr($0, RSTART + 8, RLENGTH - 13) " page table"; left = 1e15; next }
	match($0, /ionsec: 0x[0-9a-f]+-0x[0-9a-f]+/) {
		r = substr($0, RSTART + 8, RLENGTH - 8); split(r, p, "-"); len = hex(p[2]) - hex(p[1])
		if ((r in blocked) && ++c <= 16) { t = r; gsub(/0x0+/, "0x", t)
			out = out (c > 1 ? "; " : "") t " " (rname == "" ? "no buffer (kept for reuse, or the GPU driver)" : rname) }
		if (run == id) left -= len; else if (len > rleft) left -= len - rleft
		run = id; rname = left > 0 ? name : ""; rleft = left > 0 ? left : 0; started = 1 }
	END { print out (c > 16 ? "; and " c - 16 " more" : "") }'
}

# What the user is told when Android's secure memory stops the launch. What prepare or jump had changed is undone.
SECURE_STOP="Linux was not started and nothing was changed"

# prepare's list, which the app reserves in the launch's device tree. A range where Linux itself goes is a stop.
ionsec() {
	list_secure
	blocked=$(ranges_in_the_way "$WORK/reserved.txt")
	set -- $RANGES
	if [ -n "$blocked" ]; then
		nblocked=$(echo "$blocked" | grep -c .)
		fact ionsec_blocked "$nblocked of $# ranges: $(range_owners "$blocked")"
		nogo memory "Android has given its secure part (protected graphics and video) memory in the place Linux needs ($nblocked of $# ranges, the first $(echo "$blocked" | head -n 1 | sed 's/0x0*/0x/g')). $SECURE_STOP"
	fi
	for r in "$@"; do emit "OQVR_IONSEC $r"; done
	say ok ionsec "$# secure ranges"
}

# jump's: Android went on running since prepare's list, so the list is taken again. Every range must lie in what the
# launch's own device tree (LIST) keeps out of Linux's reach; one outside it was made secure since, and Linux touching
# it would hang the headset. A range that is gone, or a new one inside a reserved block, changes nothing.
ionsec_again() {
	list_secure
	check_pools "$1"
	set -- "$1" $(for r in $RANGES; do echo "c range $r"; done | not_kept "$1")
	total=${2:-?} miss=${3:-all}
	shift 3 2>/dev/null
	fact ionsec_again "$total ranges, not reserved $miss${1:+: $*}"
	[ "$miss" = 0 ] ||
		nogo memory "Android has given its secure part more memory since the launch was prepared ($miss of $total ranges are not reserved: $*). $SECURE_STOP"
	say ok ionsec "$total secure ranges just before the jump, all reserved"
}

display_off() {
	AUTOMATION_OFF=1
	DISPLAY_SLEPT=1
	# writes: the VR power manager's automation off and the sleep key: Android blanks the display itself
	bounded 15 am broadcast -a com.oculus.vrpowermanager.automation_disable > /dev/null 2>&1
	bounded 10 input keyevent 223 > /dev/null 2>&1
	wait_for 5 display_asleep
}

# The display is off: Android asleep with no display suspend blocker held, every screen off.
display_asleep() {
	p=$(bounded 10 dumpsys power 2>/dev/null | grep -E 'mWakefulness=|mHoldingDisplaySuspendBlocker=')
	d=$(bounded 10 dumpsys display 2>/dev/null | grep -E 'mScreenState=')
	echo "$p" | grep -q 'mWakefulness=Asleep' && echo "$p" | grep -q 'mHoldingDisplaySuspendBlocker=false' &&
		[ -n "$d" ] && ! echo "$d" | grep -qv 'mScreenState=OFF'
}

# --- the services the quiesce stops: their states recorded, those that were running started again by the undo ----
boot_id() { cat "$R/proc/sys/kernel/random/boot_id" 2>/dev/null; }
svc_running() { [ "$(getprop "init.svc.$1")" = running ]; }
svc_add() { case " $SVC_RUN " in *" $1 "*) ;; *) SVC_RUN="${SVC_RUN:+$SVC_RUN }$1" ;; esac; }

# Before the first stop (cwd = the staging directory): each service's init state, and those to start again (running,
# or restarting: init was bringing it back), plus an earlier launch's of this boot (in SVC_RUN already). A service with no state (never
# started this boot) or stopped stays as it is. Kept in this process and in the staging directory for a later verb.
record_services() {
	SVC_RECORDED=1
	sbid=$(boot_id)
	rec="oqvr-services 1
boot ${sbid:--}"
	states=
	for s in $SVC_NAMES; do
		st=$(getprop "init.svc.$s")
		rec="$rec
state $s ${st:--}"
		states="$states $s=${st:--}"
		case $st in running | restarting) svc_add "$s" ;; esac
	done
	for s in $SVC_RUN; do rec="$rec
start $s"; done
	fact services_before "${states# }"
	# writes: the services' record in root's staging directory (removed once they run again)
	{ echo "$rec" > "./$SVC_FILE.tmp" && mv -f "./$SVC_FILE.tmp" "./$SVC_FILE"; } 2>/dev/null ||
		nogo services "cannot record the services' states in $T/$SD_NAME"
}

# A later verb's view of the record: read only from root's 0700 staging directory at its place, made this boot (a
# restart of Android since started the services itself); only the quiesce's own service names count.
read_services_record() {
	recorded "$SVC_FILE" || return 1
	rec=$(enter_ours && cat "./$SVC_FILE")
	if [ "$(echo "$rec" | head -n 1)" != "oqvr-services 1" ]; then
		say warn services "the services' record is not readable: restart Android if tracking or the cameras do not work"
		drop_record "$SVC_FILE"
		return 1
	fi
	sbid=$(echo "$rec" | sed -n 's/^boot //p' | head -n 1)
	cur=$(boot_id)
	if [ -n "$sbid" ] && [ "$sbid" != - ] && [ -n "$cur" ] && [ "$sbid" != "$cur" ]; then
		say info services "Android restarted since the launch stopped its services: they started with it"
		drop_record "$SVC_FILE"
		return 1
	fi
	SVC_RECORDED=1
	SVC_RUN=
	for s in $(echo "$rec" | sed -n 's/^start \([a-z0-9.-]*\)$/\1/p'); do
		case " $SVC_NAMES " in *" $s "*) svc_add "$s" ;; esac
	done
	return 0
}

# Start again each recorded service that is not running; a fact and a warning name any that does not come up. The record
# goes only when all of them run.
restore_services() {
	[ -n "$SVC_RECORDED" ] || read_services_record || return 0
	if [ -z "$SVC_RUN" ]; then
		say info services "none of the services the launch stopped was running before it: they stay stopped"
		drop_record "$SVC_FILE"
		return 0
	fi
	failed=
	for s in $SVC_RUN; do
		svc_running "$s" && continue
		# writes: starts an Android service the quiesce stopped, only one that was running before it (runtime)
		bounded 10 start "$s" > /dev/null 2>&1
		wait_for 10 svc_running "$s" || failed="$failed $s=$(getprop "init.svc.$s")"
	done
	if [ -n "$failed" ]; then
		fact services_restored "failed$failed"
		say warn services "not running again:$failed; restart Android to get them back"
		not_back "services${failed} (a restart of Android brings them back)"
	else
		fact services_restored "ok $SVC_RUN"
		say ok services "running again: $SVC_RUN"
		drop_record "$SVC_FILE"
	fi
}

# The launch's modules unload themselves or are unloaded by the next line of their step; one that is still there was
# loaded by a step that was ended in between.
unload_modules() {
	for m in marker_read ion_secmap quest_kexec; do
		[ -e "$R/sys/module/$m" ] || continue
		# unloads: a module of the launch that a step left loaded
		rmmod "$m" > /dev/null 2>&1
		if [ -e "$R/sys/module/$m" ]; then
			say warn modules "$m stays loaded: restart the headset"
			not_back "the module $m (a restart of the headset removes it)"
		fi
	done
}

# Everything a launch changed put back, each thing looked at afterwards; NOT_BACK names what is not.
undo() {
	NOT_BACK=
	unload_modules
	restore_services
	# writes: drops the qkx wake lock; removes the staged files
	echo qkx > "$R/sys/power/wake_unlock" 2>/dev/null
	case " $(cat "$R/sys/power/wake_lock" 2>/dev/null) " in
	*" qkx "*)
		say warn wakelock "the qkx wake lock is still held: restart Android"
		not_back "the wake lock"
		;;
	esac
	remove_staged
	if [ -n "$AUTOMATION_OFF" ]; then
		# writes: the VR power manager's automation back on (display_off turned it off)
		if ! bounded 15 am broadcast -a com.oculus.vrpowermanager.automation_enable > /dev/null 2>&1; then
			say warn automation "the VR power manager's automation could not be turned back on"
			not_back "the VR power manager's automation"
		fi
	fi
	# writes: the wake key, after a stop once the display went to sleep (does nothing on an awake display)
	[ -n "$DISPLAY_SLEPT" ] && bounded 10 input keyevent 224 > /dev/null 2>&1
	restore_wifi
}

# --- verbs ------------------------------------------------------------------------------------------------------
# How aged Android's gauge driver has worked the pack out to be (fct_state, 0 normal to 4 oldest), for the app to put into
# the launch's device tree as read: a launch with the headset worn hides it from Linux's charger driver, which then takes
# the pack for the oldest. It goes along only while Android's charger driver finds the pack's resistor good (rblt_state
# 1). Both files show a value the drivers keep: reading them does not talk to the gauge or the charger. Anything else (5
# is unknown, -1 not worked out yet) gives no pack_age fact, never a default, and never stops the launch.
state_of() {
	# Not `bounded`: without a timeout command the state is left out, never read without a limit.
	v=$(timeout "$STATE_WAIT" head -c 32 "$1" 2>/dev/null) || v=
	echo "${v:-unreadable}" | tr '\n' ' ' | sed 's/ $//'
}
pack_age() {
	age=$(state_of "$R$GAUGE/fct_state")
	res=$(state_of "$R/sys/class/power_supply/battery/rblt_state")
	fact pack_state "fct_state $age, rblt_state $res"
	[ "$res" = 1 ] || return 0
	case $age in [0-4]) fact pack_age "$age" ;; esac
}

v_check() {
	mark check-begin
	read_plan
	checks
	check_pstore
	read_entries
	check_space
	select_loader
	check_resmem
	mark checks
	say ok check "ready to launch"
}

# The app's self-check at its start: the checks of `check` that need no plan, each one on its own, so every one is
# reported even after one fails (a check's stop line ends only its own subshell). Reads only, like `check`.
v_selfcheck() {
	for c in check_root check_android check_battery check_iomem check_apk check_platform check_volume_kernel; do
		( "$c" ) | grep -v '^OQVR_LAUNCH_END '
	done
	say ok selfcheck "done"
}

v_prepare() {
	mark prepare-begin
	enter_stage
	read_plan
	checks
	read_entries
	check_space
	select_loader
	check_resmem
	mark checks
	IN_STAGE=1
	# An earlier launch that was never undone: what it changed is this launch's to undo from here on, also when this one
	# stops before it changes anything itself.
	if read_services_record; then CHANGED=1; fi
	if recorded "$WIFI_FILE"; then
		CHANGED=1
		WIFI_WAS_ON=1
		fact wifi_was_on 1
	fi
	# What it left (loader inputs, staged files) goes before anything is probed.
	left=
	for f in $PUBLISHED $LEGACY; do
		if [ -e "$TT/$f" ] || [ -L "$TT/$f" ]; then left="$left $f"; fi
	done
	for f in $STAGE_FILES; do
		if [ -e "./$f" ] || [ -e "./$f.tmp" ]; then left="$left $SD_NAME/$f"; fi
	done
	if [ -n "$left" ]; then
		remove_published
		remove_stage_files
		say info stage "removed an earlier launch's files:$left"
	fi
	loader_params
	probe_loaders
	mark probe
	no_create_running
	# A volume this launch cannot do without: checked while nothing of Android's has changed yet.
	if [ -n "$VOLUME_MIN" ]; then
		volume_check || volume_refused
		say ok volume "the volume ($(mib "$VSIZE") MiB) passed its check"
		mark volume
	fi
	# The read-only add-on image: its facts for the app's manifest (read only; a failure leaves only it out).
	# Before the quiesce: reading the whole image takes seconds, in which Android would warn of lost tracking.
	if [ "${ADDON:-0}" = 1 ]; then
		if addon_check; then
			fact addon_ok 1
			fact addon_size "$ASIZE"
			fact addon_sha256 "$ASHA"
			say ok addon "the add-on image ($(awk -v s="$ASIZE" 'BEGIN { printf "%d", s / 1048576 }') MiB, sha256 $(echo "$ASHA" | cut -c 1-12)) goes along"
		else
			fact addon_ok 0
			say warn addon "the add-on image stays on Android: $AWHY"
		fi
		mark addon
	fi
	wifi_off
	mark wifi
	quiesce
	mark quiesce
	CHANGED=1
	copy_entry oqvr/boot/kernel.img qkx-Image
	copy_entry oqvr/boot/initramfs.img qkx-initramfs.base
	say ok copy "boot files copied out of the APK and checked"
	mark boot-files
	ionsec
	check_pools "$WORK/reserved.txt"
	mark ionsec
	pack_age
	leave_watch
	say ok prepare "prepared"
}

# The app's watch (above): whether to go on waiting, the services' record by its inode and time, and its start by prepare.
record_id() { (enter_ours && [ ! -L "./$SVC_FILE" ] && stat -c '%i.%Y' "./$SVC_FILE" 2>/dev/null); }
leave_watch() {
	app=$(plan_get app)
	case $app in '' | *[!0-9]*) return 0 ;; esac
	own=
	command -v setsid > /dev/null 2>&1 && own=setsid
	# runs: this script's watch, on its own and without this step's output, so the step can end
	$own sh "$0" watch "$app" "$(start_of "$app")" "$(record_id)" < /dev/null > /dev/null 2>&1 &
}
v_watch() {
	cd /
	n=0
	while [ $n -lt "$WATCH_MAX" ] && [ -n "$2" ] && [ "$(start_of "$1")" = "$2" ]; do
		[ "$(record_id)" = "$3" ] || return 0
		n=$((n + 1))
		sleep 1
	done
	[ -z "$3" ] || [ "$(record_id)" != "$3" ] || v_cleanup
}

made() { awk -v n="$1" '$1 == "made" && $2 == n { print $3, $4; exit }' "$WORK/plan"; }

# The APK's volume tool run once as `oqvr-volume.bin VERB`: copied into root's staging directory, checked against
# entries.txt, run and removed (the app's copy is never run as root). Its output in vout; vfact KEY reads a fact.
vtool() {
	# writes: the tool's copy in root's staging directory (0700; removed right after the run)
	set -- "$1" $(entry oqvr/bin/oqvr-volume.bin)
	vout="OQVR_VOLUME stop this APK has no volume tool"
	if [ -n "${3:-}" ] && cp "${0%/*}/oqvr-volume.bin" ./qkx-volume-tool 2>/dev/null &&
		chmod 700 ./qkx-volume-tool && sha_is ./qkx-volume-tool "$3"; then
		vout=$(./qkx-volume-tool "$1" 2>/dev/null)
	elif [ -n "${3:-}" ]; then
		vout="OQVR_VOLUME stop the volume tool differs from entries.txt"
	fi
	rm -f ./qkx-volume-tool
}
vfact() { echo "$vout" | sed -n "s/^OQVR_VOLUME_FACT $1 \([0-9a-f]*\)$/\1/p" | head -n 1; }
vpassed() { echo "$vout" | grep -qx 'OQVR_VOLUME_END 0'; }
vwhy() { echo "$vout" | sed -n 's/^OQVR_VOLUME stop //p' | head -n 1; }

# A volume create goes on when the app that started it is gone, and writes up to 40 GiB to the storage the loader is about
# to freeze: no launch until it is done, whether or not this launch takes a volume. The tool's `state` only reads. When it
# stops, no create runs either: a create makes the same checks before it writes.
no_create_running() {
	[ -f "${0%/*}/oqvr-volume.bin" ] || return 0
	vtool state
	! echo "$vout" | grep -qx 'OQVR_VOLUME_FACT unfinished running' ||
		nogo creating "a read-write volume is still being written to the headset's storage: wait until it is done, then launch"
	vpassed || say warn volume "whether a volume is still being made could not be read ($(vwhy))"
}

# The add-on image's check (prepare and jump): AINO, ASIZE, ASHA; 1 with AWHY when it does not go along.
addon_check() {
	AINO= ASIZE= ASHA= AWHY=
	if ! loader_has ./qkx.ko addon charp; then
		AWHY="this loader cannot map an add-on image"
		return 1
	fi
	vtool addon-check
	AINO=$(vfact addon_ino) ASIZE=$(vfact addon_size) ASHA=$(vfact addon_sha256)
	if ! vpassed; then
		AWHY="its check did not pass ($(vwhy))"
		return 1
	fi
	addon_facts_ok "$AINO" "$ASIZE" "$ASHA" || { AWHY="its check gave values the loader would refuse"; return 1; }
}
# Linux writes to the storage's own blocks, where the loader found the volume's file, so a wrong position could damage
# Android's data. These are the kernels whose filesystem code was compared with the tested one's (cip124-st8).
volume_kernel() {
	case $REL in
	4.19.315-cip110-g* | 4.19.325-cip123-st7-g* | 4.19.325-cip124-st8-g* | 4.19.325-cip128-st12-g* | \
	4.19.325-cip132-st16-g*) return 0 ;;
	esac
	return 1
}
# The app's self-check says it before the user makes a volume; `prepare` stops for it.
check_volume_kernel() {
	REL=$(uname -r)
	volume_kernel || nogo kernel "Linux's storage was not checked on Android kernel $REL"
}
# The read-write volume's check (jump, and prepare when the launch needs it): VINO, VSIZE, VNONCE; 1 with VWHY when it
# does not go along. Only a loader that knows the volume gets it. The size against VOLUME_MIN, if there is one: too
# small a volume fills up, and what Linux's programs then write is lost.
volume_check() {
	VINO= VSIZE= VNONCE= VWHY=
	volume_kernel || { VWHY="this loader's use of a volume was not checked for Android kernel $REL"; return 1; }
	if ! loader_has ./qkx.ko volume charp; then
		VWHY="this loader cannot map the volume"
		return 1
	fi
	# Without this parameter the loader would jump without the volume.
	if [ -n "$VOLUME_MIN" ] && ! loader_has ./qkx.ko volume_required bool; then
		VWHY="this loader cannot insist on the volume"
		return 1
	fi
	vtool check
	VINO=$(vfact ino) VSIZE=$(vfact size) VNONCE=$(vfact nonce)
	if ! vpassed; then
		VWHY="the volume check did not pass ($(vwhy))"
		return 1
	fi
	volume_facts_ok "$VINO" "$VSIZE" "$VNONCE" || { VWHY="the volume check gave values this launch cannot take (inode $VINO, size $VSIZE: at most 536870911 and 51539607552)"; return 1; }
	if [ -n "$VOLUME_MIN" ] && awk -v s="$VSIZE" -v m="$VOLUME_MIN" 'BEGIN { exit !(s < m * 1048576) }'; then
		VWHY="the volume is $(mib "$VSIZE") MiB, $VOLUME_MIN MiB is the least"
		return 1
	fi
}
mib() { awk -v s="$1" 'BEGIN { printf "%d", s / 1048576 }'; }
# The stop of a launch that needs the volume: what was found (VWHY), what to do. Deleting it is named
# only for what a new volume cures (its size, its blocks, a canary): any other failure may pass, its contents intact.
volume_refused() {
	do="restart the headset and try again; if it happens again, make a report (do not delete the volume)"
	case $VWHY in
	"this loader"*) do="report this Quest OS build, so its loader can be updated" ;;
	*"(no volume)") do="create one in the app" ;;
	"the volume is "* | *"(size "* | *"(extents: "* | *"(canary of group "*)
		do="delete it in the app (its contents are lost) and create a new one" ;;
	esac
	nogo volume "$VWHY: $do"
}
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
		image | initrd | dtb | handoff | apk | apk_* | extra | extra_* | addon | addon_* | volume | volume_* | \
		key_selftest | raw_read_ok | test_* | \
		selfcheck_only | preflight_only | warm_reset_test | watchdog_control | post_shutdown_probe | bypass_resolve_only)
			nogo params "loader-params.txt sets $w" ;;
		esac
	done
	[ "$nexec" = 1 ] || nogo params "loader-params.txt lacks execute=1 (once)"
}

v_jump() {
	# Everything prepare changed is this step's to undo, from any stop on.
	CHANGED=1
	mark jump-begin
	enter_stage
	read_plan
	WIFI_WAS_ON=$(plan_get wifi_was_on)
	checks
	read_entries
	select_loader
	mark checks
	for f in qkx-Image qkx-initramfs.base qkx.ko qkx_marker.ko ion_secmap.ko; do
		[ -f "./$f" ] || nogo stage "$f missing: run prepare first"
	done
	staged_loader
	loader_params
	stage_made boot.dtb qkx-boot.dtb
	stage_made manifest.json qkx-manifest.json
	stage_made reserved.txt qkx-reserved.txt
	[ "$(size_of ./qkx-boot.dtb)" -le "$DTB_MAX" ] || nogo stage "the DTB is over the handoff's limit"
	# The display panel: the device tree that goes to the loader must name this headset's and no other.
	found=$(panel_strings ./qkx-boot.dtb | tr '\n' ' ')
	[ "$found" = "$PANEL_DT " ] || nogo app "the launch device tree is for another display panel: it names ${found:-none }(this headset's is $panel; accepted: $PANEL_DT, once). Nothing was launched"
	say ok panel "the launch device tree is for this headset's panel ($PANEL_DT)"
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
	# mapped beside the APK; the manifest must name it with this size and sha256. EXTRA collects the loader's
	# parameters for the files beside the APK (the user's files, the add-on image, the volume): each one appends.
	EXTRA=
	XSHA=
	set -- $(made user-files.cpio)
	if [ -n "${1:-}" ]; then
		awk -v n="$1" -v m="$EXTRA_MAX" 'BEGIN { exit !(n + 0 > 0 && n + 0 <= m + 0) }' ||
			nogo stage "user-files.cpio is not 1 byte to 64 MiB"
		stage_made user-files.cpio qkx-user.cpio
		# the length and sha256 stage_made has just checked the copy against
		XSIZE=$1 XSHA=$2
		tr -d '\n' < ./qkx-manifest.json | grep -q "\"name\": \"qkx-user.cpio\", *\"size\": $XSIZE, *\"sha256\": \"$XSHA\"" ||
			nogo stage "the manifest does not name the user's files with their size and sha256"
	fi
	# The read-only add-on image, if the app named it in the manifest after prepare (`made addon.sqfs SIZE SHA256`):
	# checked again, and it must still be that file; the loader maps it read-only by inode and size.
	AINO=
	set -- $(made addon.sqfs)
	if [ -n "${1:-}" ]; then
		[ "${ADDON:-0}" = 1 ] || nogo addon "the plan names an add-on image but does not ask for one"
		tr -d '\n' < ./qkx-manifest.json | grep -q "\"name\": \"addon.sqfs\", *\"size\": $1, *\"sha256\": \"$2\"" ||
			nogo addon "the manifest does not name the add-on image with its size and sha256"
		AMADE_SIZE=$1 AMADE_SHA=$2
		addon_check || nogo addon "the add-on image no longer passes: $AWHY"
		[ "$ASIZE" = "$AMADE_SIZE" ] && [ "$ASHA" = "$AMADE_SHA" ] || nogo addon "the add-on image changed since prepare"
		EXTRA="$EXTRA addon=/data/misc/oqvr/addon.sqfs addon_ino=$AINO addon_size=$ASIZE"
		say ok addon "the add-on image goes along (read-only)"
	elif [ "${ADDON:-0}" = 1 ]; then
		say info addon "no add-on image in this launch"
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
		EXTRA="$EXTRA extra=$T/qkx-user.cpio extra_ino=$XINO extra_size=$XSIZE"
		say ok files "the user's files staged ($XSIZE bytes)"
	else
		rm -f "${TT:?}/qkx-user.cpio"
		say info files "no user's files: Linux uses what its image carries"
	fi
	# The read-write volume, if the app asks for it: oqvr-volume checks it (pin, extents, every canary) and gives
	# its inode, size and nonce, which bind the loader to this file.
	if [ "${VOLUME:-0}" = 1 ]; then
		if volume_check; then
			EXTRA="$EXTRA volume=/data/misc/oqvr/rw-volume.img volume_ino=$VINO volume_size=$VSIZE volume_nonce=$VNONCE${VOLUME_MIN:+ volume_required=1}"
			say ok volume "the volume ($(mib "$VSIZE") MiB) goes along"
		elif [ -n "$VOLUME_MIN" ]; then
			volume_refused
		else
			say warn volume "$VWHY: Linux starts without it"
		fi
	fi
	mark published
	sync
	say ok stage "loader inputs staged and checked"
	mark staged
	# The loader's self-check once more, with the jump's whole line, right before the display goes off.
	selfcheck ./qkx.ko "$LOADER_SHA" $EXTRA || {
		# The volume, not this Android build, is why: the display is still on.
		[ -z "$SC_VOL" ] || { VWHY=$SC_WHY; volume_refused; }
		[ -z "$SC_AGAIN" ] || selfcheck_again "$SC_WHY"
		nogo selfcheck "loader $LOADER_GROUP: $SC_WHY: $UNSUPPORTED. Nothing was launched"
	}
	say ok selfcheck "loader $LOADER_GROUP passed its self-check with the jump's parameters"
	mark selfcheck
	fact reset_reason "$(dmesg 2>/dev/null | grep -iE 'Power-off reason' | tail -n 1 | sed 's/^\[[^]]*\] *//')"

	say info jump "the display goes dark now; to return to Android later, hold the power key 3-6 s"
	display_off || { bounded 10 input keyevent 224 > /dev/null 2>&1; nogo display "the display did not go to sleep"; }
	mark display-off
	ionsec_again ./qkx-reserved.txt
	mark ionsec-again
	# The last mark (the loader follows within the checks below; none in between them and the loader).
	mark loader
	# The loader's inputs checked one last time, right before the loader opens them.
	for a in "qkx-Image $KSHA" "qkx-initramfs $ISHA" "qkx-boot.dtb $DSHA" "qkx-manifest.json $MSHA" ${XSHA:+"qkx-user.cpio $XSHA"}; do
		published_ok "${a%% *}" "${a#* }"
	done
	if [ -n "$XSHA" ]; then
		set -- $(stat -c '%i %s' "$TT/qkx-user.cpio" 2>/dev/null)
		[ "${1:-}" = "$XINO" ] || nogo stage "qkx-user.cpio was replaced"
	fi
	if [ -n "$AINO" ]; then
		set -- $(stat -c '%i %s' "$R/data/misc/oqvr/addon.sqfs" 2>/dev/null)
		[ "${1:-}" = "$AINO" ] && [ "${2:-}" = "$ASIZE" ] || nogo stage "the add-on image was replaced"
	fi
	sha_is ./qkx.ko "$LOADER_SHA" || nogo stage "qkx.ko changed"
	log_mark
	# writes: the loader; with execute=1 it does not return when the jump happens
	insmod ./qkx.ko image=$T/qkx-Image initrd=$T/qkx-initramfs dtb=$T/qkx-boot.dtb $PARAMS handoff=1 \
		apk_package=$PKG apk="$APK" apk_ino="$INO" apk_size="$SIZE" apk_manifest=$T/qkx-manifest.json $EXTRA
	rc=$?
	dmesg 2>/dev/null | grep quest_kexec | tail -n 5 | sed 's/^/OQVR_FACT loader /'
	rmmod quest_kexec > /dev/null 2>&1
	bounded 10 input keyevent 224 > /dev/null 2>&1
	if [ -n "$VOLUME_MIN" ] && loader_refused_volume "$(log_since)"; then
		VWHY="the loader refused the volume ($VREF)"
		volume_refused
	fi
	nogo jump "the loader returned (insmod rc $rc) without jumping: nothing was launched"
}

# After a launch that did not happen, a verb that ended part-way, and after the return to Android: everything a launch
# changed put back. RC 1 (and the fact undo_left) while something is not, so the app keeps its note and tries again.
v_cleanup() {
	case ${1:-} in
	wifi-on) WIFI_WAS_ON=1 ;;
	wifi-keep) WIFI_KEEP=1 ;;
	esac
	# writes: removes a link someone put in the staging directory's place (the link only)
	[ ! -L "$STAGE_DIR" ] || rm -f "${STAGE_DIR:?}"
	# A step still at work (its app was closed, or gave up on it) undoes its own changes; undoing them under it would
	# leave it to stop the services again afterwards.
	if ! alone; then
		say info busy "waiting for a launch step that is still running (process $RUN_PID)"
		wait_for "$RUN_WAIT" alone || busy
	fi
	AUTOMATION_OFF=1
	CHANGED=1
	finish
	if [ -n "$NOT_BACK" ]; then
		say warn cleanup "not everything is back: $NOT_BACK"
		emit "OQVR_LAUNCH_END 1"
		exit 1
	fi
	say ok cleanup "staged files removed"
}

[ "$(id -u 2>/dev/null)" = 0 ] || { say stop root "not running as root"; echo "OQVR_LAUNCH_END 1"; exit 1; }
VERB=${1:-}
WORK=${2:-}
case $VERB in
prepare | jump) trap app_gone PIPE HUP INT TERM ;;
cleanup | watch) GONE=1; trap : PIPE HUP INT TERM ;;
esac
case $VERB in
check | prepare | jump)
	case $WORK in /data/user/0/$PKG/* | /data/data/$PKG/*) ;; *) [ -n "$R" ] || nogo args "work directory $WORK is not the app's" ;; esac
	"v_$VERB"
	# prepare's files stay for jump; its mark goes before the app hears that it ended.
	leave_stage
	;;
cleanup) v_cleanup "$WORK" ;;
watch) v_watch "$WORK" "${3:-}" "${4:-}" ;;
selfcheck) v_selfcheck ;;
*) echo "usage: launch.sh check|prepare|jump WORK | cleanup [wifi-on|wifi-keep] | selfcheck" >&2; exit 2 ;;
esac
emit "OQVR_LAUNCH_END 0"
