#!/bin/busybox sh
# SPDX-License-Identifier: GPL-2.0-only
# Stage 1 of the mainline init for the Meta Quest 2: PID 1 of the initramfs, the trust chain and the way back only.
# It ends in switch_root to the release root image, where systemd runs every service (stage 2).
#
# Derived from the initramfs init.sh of quest-kexec (https://github.com/Mac898/quest-kexec,
# a fork of https://github.com/YusufOzmen01/quest-kexec; GPL-2.0): same gadget, MACs and IPs.
#
# In order:
#   1. the hardware watchdog, first act: a petter process opens qcom_wdt's /dev/watchdogN and pets it every PET_EVERY
#      s while the monitor finishes its passes and this script goes on (never the magic 'V'). The loader hands over a running APSS WDT that
#      the kernel pets only until watchdog.open_timeout=; a hang of the kernel, this script or the monitor ends in
#      Android (bark at 29 s: panic and warm reset; else the bite at 30 s);
#   2. the stage-1 services from this archive (oqvr-init-service): the status LED, the kernel log follower, the screen
#      and the monitor (battery, thermal and fan limits; its action is the return to Android). Stage 2 runs its own
#      (oqvr-service, as units); the parts both run are one library (lib/oqvr/service.sh here);
#   3. the mode: oqvr_boot_deadman= on the command line = a host drives this boot (stage 2 then runs the dead-man
#      and loads no module group of its own), else the headset runs on its own;
#   4. the USB link: a USB Ethernet (NCM) gadget bound to the UDC (UDC_WAIT s at most). No UDC: the LED diagnostic
#      code is played (LEDCODE_CYCLES cycles, LEDCODE_MAX s at most), then a host-driven boot returns to Android; one
#      running on its own goes on without USB meanwhile (the display, the monitor and the power key are its way back).
#      Whether stage 2 opens the USB shell (and with a login) is decided here, from the command line and the
#      user's settings (/tmp/oqvr/usb-shell);
#   5. `oqvr-init-bringup`: the plan's display and UFS modules with their gates (every disk read-only), the root
#      image from the userdata handoff checked against the launching app's manifest and mounted read-only at
#      /newroot, the headset's own firmware and calibration from the app checked into RAM, the launch's add-on
#      image checked for stage 2, the plan and the user's settings copied for stage 2 (/run/oqvr). A module load or a
#      storage read in it that does not come back ends in Android: S1_STEP_MAX;
#   6. the handover: the stage-1 services stopped, the petter pets a last time and closes the device without 'V'
#      (the watchdog keeps running), /dev, /proc, /sys, /run and /tmp moved into the new root, then switch_root to
#      systemd, which opens the watchdog within its timeout (RuntimeWatchdogSec) and pets it from then on.
# Any failure before 6 is the return to Android (oqvr-init-return, from this archive) with the reason in pmsg.
#
# State: /run/oqvr (tmpfs), also reached as /tmp/oqvr (a link, in both stages); switch_root carries /run and /tmp
# (with the link) over, so the link is there before systemd starts its first unit.
# Logs: `stage NAME STATUS DETAIL` lines to the kernel log (so the pstore console), /tmp/oqvr/log/stages and pmsg.
# Test mode: a test harness may run this script as an ordinary process with every path under OQVR_TEST_ROOT.
# Test mode is impossible as PID 1. A prototype archive (/etc/oqvr/proto, qemu only; the release build never adds
# it) takes any watchdog device and has no USB gadget.
UDC_WAIT=60
WDT_DEVICE=17c10000.watchdog
# The petter: a pet every PET_EVERY s (a third of the 30 s timeout) while the monitor's last pass is at most
# PET_MON_STALE s old.
PET_EVERY=10
PET_MON_STALE=60
# The petter also stops once this script has not come round one of its waits for PET_INIT_STALE s (init_alive).
PET_INIT_STALE=60
# The bring-up: at most S1_STEP_MAX s from one line of its output (a module loaded, a stage done) to the next, else the
# return. The slowest step of 55 recorded boots took 2.3 s; the longest wait of its own is 60 s, and an add-on image
# of the largest size (2 GiB) takes some 13 s to check at the 170 MB/s measured.
S1_STEP_MAX=120
# LED code. LEDCODE_MAX >= 3 x the longest possible cycle (158.60 s, `tools/led_code.py worst`) + 5 %
# write overhead + setup (regdump read <= LC_RD_WAIT).
LEDCODE_CYCLES=3
LEDCODE_MAX=510
LEDCODE_BRIGHT=255
LC_RD_WAIT=5
# The handover: seconds the petter gets to pet a last time and close the device.
HANDOVER_WAIT=5
NEWROOT=/newroot

R=
LOG_OUT=/dev/kmsg
if [ "$$" != 1 ]; then
	case $OQVR_TEST_ROOT in
	/?*) ;;
	*) echo "oqvr-init: not PID 1 and no OQVR_TEST_ROOT; refusing to run" >&2; exit 1 ;;
	esac
	real=$(cd "$OQVR_TEST_ROOT" 2>/dev/null && pwd -P)
	case $real in
	''|/|//) echo "oqvr-init: bad OQVR_TEST_ROOT; refusing to run" >&2; exit 1 ;;
	esac
	if [ ! -f "$OQVR_TEST_ROOT/OQVR_TEST_ROOT" ]; then
		echo "oqvr-init: OQVR_TEST_ROOT has no marker file; refusing to run" >&2
		exit 1
	fi
	R=$OQVR_TEST_ROOT
	LOG_OUT=$R/console.log
fi

export PATH=$R/bin:$R/sbin
export HOME=/root
export TERM=vt100
PROTO=
[ -e "$R/etc/oqvr/proto" ] && PROTO=1
if [ -z "$R" ]; then
	# Applet links are in the initramfs (build.py); no `busybox --install` (it would
	# bring back the stripped applets).
	mount -t proc proc /proc
	mount -t sysfs sysfs /sys
	mount -t devtmpfs devtmpfs /dev
	mkdir -p /dev/pts /config /tmp /run
	mount -t devpts devpts /dev/pts
	[ -n "$PROTO" ] || mount -t configfs configfs /config
	# The RAM disks' sizes. Their pages cannot be reclaimed and there is no swap, so what they may take together has to
	# leave the programs room: without a size each may take half of the RAM (5.2 GiB), both all of it, and the kernel then
	# ends programs while the files stay. 2.25 GiB together leave 2.9 GiB.
	#   /run  1792 MiB: the largest thing kept there is a camera recording of a PC-driven session (1 GiB, plus 256 MiB
	#         for one packed part of it), beside up to 450 MiB of test bundles, state and logs. On a boot of its own the
	#         logs are the most of it, each bounded, together under 500 MiB
	#   /tmp  512 MiB: the kernel log (whole on a PC-driven boot), a replaced bundle (about 150 MiB with its archive) and
	#         the services' private /tmp
	mount -t tmpfs -o mode=1777,nosuid,nodev,size=512m tmpfs /tmp
	mount -t tmpfs -o mode=0755,nosuid,nodev,size=1792m run /run
fi
# The state directory in /run (carried into stage 2), reached as /tmp/oqvr as well.
mkdir -p "$R/run/oqvr"
chmod 755 "$R/run/oqvr"
# The monitor's kernel-log counts: a few one-page files on a RAM disk of their own, so that whatever fills the others
# leaves room for them. 1 MiB is far above what they take; not mounted, they are plain files in the state directory.
mkdir -p "$R/run/oqvr/guard"
[ -n "$R" ] || mount -t tmpfs -o mode=0755,nosuid,nodev,noexec,size=1m oqvr-guard /run/oqvr/guard
[ -e "$R/tmp/oqvr" ] || ln -s ../run/oqvr "$R/tmp/oqvr"
exec >>"$LOG_OUT" 2>&1

log() { echo "oqvr-init: [${UP:-?}s] $*"; }
# logk: a log line at the kernel's error level, for the return and reset lines the host checks in the pstore console
# after the return. A running client lowers the console level for its run (`dmesg -n 4`: only errors and worse are
# drawn); a line written at the default level is then still in the kernel log but never reaches a console, so not
# console-ramoops either. A test run (LOG_OUT a file) gets the plain line.
logk() {
	if [ "$LOG_OUT" = /dev/kmsg ]; then echo "<3>oqvr-init: [${UP:-?}s] $*"; else log "$*"; fi
}

# --- Logs kept for remote debugging ------------------------------------------
# RAM: /tmp/oqvr/log (stage lines, the monitor's samples) and /tmp/kernel.log (the kernel log follower), each
# bounded (KLOG_MAX, MONLOG_MAX, one older file kept). Nothing survives a reset there.
# pstore pmsg (/dev/pmsg0): a 128 KiB ring in the reserved ramoops memory, kept across the warm return; after it,
# Android shows it as /sys/fs/pstore/pmsg-ramoops-0. Every record is one line "oqvr <uptime> <text>" of printable
# ASCII (anything else becomes '?'): Android's own pmsg records start with a binary header that plain text
# cannot form, so its readers skip ours. Never in any log: Wi-Fi credentials, pairing PINs, camera images.
LOGDIR=$R/tmp/oqvr/log
PMSG_DEV=$R/dev/pmsg0
# /tmp/oqvr holds the RAM state of this init and its programs (made here with the log directory; the two
# reset paths make it again before taking their lock, so a missing folder can never look like a held lock).
mkdir -p "$LOGDIR" 2>/dev/null
# A critical thermal trip in stage 1: the kernel runs this program, and warm-resets by itself if it cannot, or if
# the headset is still up 60 s later. Stage 2's own program takes over at the handover.
# writes: the path of the kernel's power-off helper (kernel.poweroff_cmd)
poweroff_cmd() { [ ! -e "$2/sys/kernel/poweroff_cmd" ] || echo "$1" 2>/dev/null > "$2/sys/kernel/poweroff_cmd"; }
poweroff_cmd "/bin/oqvr-init-return thermal-critical" "$R/proc"

# pmsg_put TEXT: one record. Best-effort; no pmsg device (or test mode without the fake one): nothing.
pmsg_put() {
	if [ -c "$PMSG_DEV" ] || { [ -n "$R" ] && [ -f "$PMSG_DEV" ]; }; then
		pm=$(printf '%s' "$*" | tr -c ' -~' '?')
		echo "oqvr ${UP:-?} $pm" 2>/dev/null >> "$PMSG_DEV"
	fi
}

# stage NAME STATUS [DETAIL]: a boot-stage line with the uptime to the kernel log (so also the pstore console),
# /tmp/oqvr/log/stages and pmsg.
stage() {
	uptime_s
	st_f=
	read -r st_f _ 2>/dev/null < "$R/proc/uptime"
	st_l="stage $1 $2${3:+ $3} t=${st_f:-?}s"
	log "$st_l"
	echo "$st_l" 2>/dev/null >> "$LOGDIR/stages"
	pmsg_put "$st_l"
}

# (2>/dev/null goes before the input redirect: a failing "< file" reports its error before any later
# redirect applies, which would put a line on /dev/kmsg every pass.)
# Whole seconds of uptime in UP (UP_OK=1). If /proc/uptime can't be read, UP is huge and UP_OK empty,
# so every deadline counts as expired (fail towards the reset).
uptime_s() {
	UP=
	UP_OK=
	read -r UP _ 2>/dev/null < "$R/proc/uptime"
	UP=${UP%%.*}
	case $UP in
	''|*[!0-9]*) UP=999999 ;;
	*) UP_OK=1 ;;
	esac
}

# NUM = $1 as a decimal integer if it is 1..6 digits once leading zeros are dropped
# (shell arithmetic would read 0900 as bad octal); otherwise NUM is empty, return 1.
to_num() {
	NUM=$1
	case $NUM in
	''|*[!0-9]*) NUM=; return 1 ;;
	esac
	while :; do
		case $NUM in
		0?*) NUM=${NUM#0} ;;
		*) break ;;
		esac
	done
	[ ${#NUM} -le 6 ] || { NUM=; return 1; }
}

# Every wait of this script that can last calls this at each pass; the petter reads the stamp.
init_alive() { echo "$UP" 2>/dev/null > "$R/tmp/oqvr/boot-init-alive"; }

hold_forever() { while :; do sleep 3600; done; }

# Print the device node of the qcom_wdt instance at $WDT_DEVICE, if registered (a prototype archive: the first
# watchdog device).
find_wdt() {
	for w in "$R"/sys/class/watchdog/watchdog*; do
		[ -e "$w/device" ] || [ -n "$PROTO" ] || continue
		if [ -z "$PROTO" ]; then
			case $(readlink -f "$w/device") in
			*/"$WDT_DEVICE") ;;
			*) continue ;;
			esac
		fi
		d=$R/dev/${w##*/}
		if [ -c "$d" ] || { [ -n "$R" ] && [ -f "$d" ]; }; then
			echo "$d"
			return 0
		fi
	done
	return 1
}

# The hardware watchdog: the petter. Its own process, started as the init's first act, opens the device once and
# keeps it open until the handover, writing one byte that is not 'V' every PET_EVERY s. It never writes 'V', so
# neither it nor its death can stop the watchdog: a petter that is killed or dies closes the device without the
# magic character, which leaves the watchdog running with nobody petting it (bark at 29 s: panic, then the warm
# reset; else the bite at 30 s). It stops petting (and keeps the device open, unwritten) when the monitor has not
# finished a pass for PET_MON_STALE s (/tmp/oqvr/boot-mon-alive): a hung monitor means nothing on the headset is
# watching the battery and the heat any more, so the device returns to Android. The same for the init itself: no pass
# of one of its waits for PET_INIT_STALE s (/tmp/oqvr/boot-init-alive). It also stops once a return to
# Android is under way (/tmp/oqvr/boot-warm.lock), so the watchdog backs up the warm reset.
# The handover (/tmp/oqvr/s1-handover): one last pet, so PID 1 of stage 2 has the whole timeout to open the device,
# then the device closed without 'V' (it keeps running, unpetted, until systemd opens it) and the petter exits.
# State for reads: /tmp/oqvr/boot-wdt.
wdt_petter() {
	trap '' HUP INT TERM
	if ! command exec 3>"$1"; then
		log "watchdog: $1 could not be opened; nobody pets it (if it runs, the kernel pets it until watchdog.open_timeout, then it bites)"
		pmsg_put "watchdog: $1 could not be opened; nobody pets it after watchdog.open_timeout"
		echo "state=open-failed dev=$1" 2>/dev/null > "$R/tmp/oqvr/boot-wdt"
		exit 1
	fi
	uptime_s
	wp_t0=$UP
	wp_last=
	wp_n=0
	wp_err=
	wp_seen=
	wp_k=0
	wp_iseen=
	wp_ik=0
	wp_stop=
	log "watchdog $1 held open by the petter: a pet every ${PET_EVERY}s while the monitor runs (never 'V')"
	while :; do
		uptime_s
		if [ -e "$R/tmp/oqvr/s1-handover" ]; then
			wp_x=
			[ -z "$wp_stop" ] && printf . 2>/dev/null >&3 && wp_n=$((wp_n + 1)) && wp_x=" after a last pet"
			read -r wp_f _ 2>/dev/null < "$R/proc/uptime"
			command exec 3>&-
			log "watchdog: handover: $1 closed without 'V' at uptime ${wp_f}s$wp_x ($wp_n pets); it runs on until PID 1 of stage 2 opens it"
			echo "state=handed-over dev=$1 pets=$wp_n closed=$wp_f" 2>/dev/null > "$R/tmp/oqvr/boot-wdt"
			exit 0
		fi
		if [ -n "$wp_stop" ]; then
			sleep 1
			continue
		fi
		# A return under way (the return's lock): no more pets, so the watchdog backs up its warm reset.
		if [ -d "$R/tmp/oqvr/boot-warm.lock" ]; then
			log "watchdog: a return to Android is under way; petting stopped at pet $wp_n (last at uptime ${wp_last:-none}s): the watchdog backs it up"
			echo "state=stopped why=return dev=$1 pets=$wp_n last=${wp_last:-none} up=$UP" 2>/dev/null > "$R/tmp/oqvr/boot-wdt"
			wp_stop=1
			continue
		fi
		# The monitor's age: by uptime, and by this loop's own passes (>= 1 s each) since the stamp last
		# changed, so a jump of the clock alone never stops the petting early.
		wp_ma=
		read -r wp_ma _ 2>/dev/null < "$R/tmp/oqvr/boot-mon-alive"
		if [ "$wp_ma" != "$wp_seen" ]; then wp_seen=$wp_ma; wp_k=0; else wp_k=$((wp_k + 1)); fi
		if to_num "$wp_ma"; then wp_age=$((UP - NUM)); else wp_age=$((UP - wp_t0)); fi
		if [ "$wp_age" -ge "$PET_MON_STALE" ] && [ "$wp_k" -ge "$PET_MON_STALE" ]; then
			log "watchdog: the monitor has not finished a pass for ${wp_age}s; petting stopped at pet $wp_n (last at uptime ${wp_last:-none}s): the watchdog returns the device to Android"
			pmsg_put "watchdog: monitor silent ${wp_age}s; petting stopped"
			echo "state=stopped why=monitor-silent-${wp_age}s dev=$1 pets=$wp_n last=${wp_last:-none} up=$UP" 2>/dev/null > "$R/tmp/oqvr/boot-wdt"
			wp_stop=1
			continue
		fi
		# The init's age, the same way.
		wp_ia=
		read -r wp_ia _ 2>/dev/null < "$R/tmp/oqvr/boot-init-alive"
		if [ "$wp_ia" != "$wp_iseen" ]; then wp_iseen=$wp_ia; wp_ik=0; else wp_ik=$((wp_ik + 1)); fi
		if to_num "$wp_ia"; then wp_iage=$((UP - NUM)); else wp_iage=$((UP - wp_t0)); fi
		if [ "$wp_iage" -ge "$PET_INIT_STALE" ] && [ "$wp_ik" -ge "$PET_INIT_STALE" ]; then
			log "watchdog: the init has not gone on for ${wp_iage}s (limit ${PET_INIT_STALE}s); petting stopped at pet $wp_n (last at uptime ${wp_last:-none}s): the watchdog returns the device to Android"
			pmsg_put "watchdog: init silent ${wp_iage}s (limit ${PET_INIT_STALE}s); petting stopped"
			echo "state=stopped why=init-silent-${wp_iage}s dev=$1 pets=$wp_n last=${wp_last:-none} up=$UP" 2>/dev/null > "$R/tmp/oqvr/boot-wdt"
			wp_stop=1
			continue
		fi
		if [ -z "$wp_last" ] || [ "$UP" -ge $((wp_last + PET_EVERY)) ]; then
			if printf . 2>/dev/null >&3; then
				wp_err=
			elif [ -z "$wp_err" ]; then
				wp_err=1
				log "watchdog: a write to $1 failed (pet $wp_n); trying again every pass"
			fi
			wp_last=$UP
			wp_n=$((wp_n + 1))
			echo "state=petting dev=$1 pets=$wp_n last=$wp_last every=$PET_EVERY monitor_age=$wp_age" 2>/dev/null > "$R/tmp/oqvr/boot-wdt"
		fi
		# One second, or less when the handover comes, which waits for this loop.
		wp_z=0
		while [ "$wp_z" -lt 10 ] && [ ! -e "$R/tmp/oqvr/s1-handover" ]; do
			sleep 0.1
			wp_z=$((wp_z + 1))
		done
	done
}

# First act: the petter takes the watchdog over from the kernel.
uptime_s
init_alive
if wdt_dev=$(find_wdt); then
	wdt_petter "$wdt_dev" &
	echo $! > "$R/tmp/oqvr/boot-wdt.pid"
	log "watchdog $wdt_dev: petter started (pid $!)"
else
	log "no qcom_wdt device for $WDT_DEVICE at init start; nothing to take over or pet"
fi

# The return to Android from stage 1 (oqvr-init-return in this archive): it never returns. The services are left running
# (the monitor keeps watching, the LED shows the return).
fail() {
	stage stage1 FAIL "$1"
	exec oqvr-init-return "stage 1: $1"
}

# A stage-1 service from this archive, in its own session (the handover stops it with its whole process group).
svc_start() {
	setsid oqvr-init-service "$1" < /dev/null > /dev/null 2>&1 &
	echo "$!" > "$R/tmp/oqvr/s1-$1.pid"
	SVC_PIDS="$SVC_PIDS $!"
	log "$1: oqvr-init-service $1 started (pid $!)"
}

# The LED stage for the status LED's worker (oqvr-init-service led), a /tmp write only.
led_stage() { echo "$1" 2>/dev/null > "$R/tmp/oqvr/led-state"; }

# The LED code player's LED access (the worker, oqvr-init-service led, has the same).
led_w() { echo "$2" 2>/dev/null > "$1" || LED_ERR=1; }

# LED_MAX = max_brightness of LED dir $1 (255 if unreadable).
led_max() {
	m=
	read -r m _ 2>/dev/null < "$1/max_brightness"
	if to_num "$m" && [ "$NUM" -gt 0 ]; then LED_MAX=$NUM; else LED_MAX=255; fi
}


# Sets LED_NAMES (every LED, for the log), LED_RED/LED_GREEN (single-colour LED dirs) and
# LED_MC/LED_MC_IDX (multicolour LED dir and its multi_index; only if no single ones).
# LED_BLUE (single blue LED) is used by the LED code player and by the white stage only.
led_scan() {
	LED_NAMES=
	LED_RED=
	LED_GREEN=
	LED_BLUE=
	LED_MC=
	LED_MC_IDX=
	for d in "$R"/sys/class/leds/*; do
		[ -e "$d" ] || continue
		n=${d##*/}
		LED_NAMES="$LED_NAMES $n"
		[ -e "$d/flash_brightness" ] && continue
		if [ -e "$d/multi_index" ]; then
			idx=
			read -r idx 2>/dev/null < "$d/multi_index"
			case " $idx " in
			*" red "*|*" green "*)
				if [ -z "$LED_MC" ]; then LED_MC=$d; LED_MC_IDX=$idx; fi ;;
			esac
			continue
		fi
		case :$n: in
		*:red:*) [ -n "$LED_RED" ] || LED_RED=$d ;;
		*:green:*) [ -n "$LED_GREEN" ] || LED_GREEN=$d ;;
		*:blue:*) [ -n "$LED_BLUE" ] || LED_BLUE=$d ;;
		esac
	done
	if [ -n "$LED_RED$LED_GREEN" ]; then LED_MC=; LED_MC_IDX=; fi
}

# UDCS = names in /sys/class/udc, space-separated (empty if none).
udc_list() {
	UDCS=
	for c in "$R"/sys/class/udc/*; do
		[ -e "$c" ] && UDCS="$UDCS ${c##*/}"
	done
	UDCS=${UDCS# }
}

# At the no-UDC timeout: which devices still wait for a supplier.
# debugfs is mounted read-only, only here (nobody can reach the shell anyway). Runs in
# the LED code player (a background process), so it can never delay the reset. Only
# devices_deferred is read; never pinctrl/ or gpio (they touch hardware state).
diag_deferred() {
	f=$R/sys/kernel/debug/devices_deferred
	if [ -z "$R" ] && [ ! -e "$f" ]; then
		mount -t debugfs -o ro debugfs /sys/kernel/debug 2>/dev/null ||
			log "deferred: debugfs mount failed"
	fi
	if [ ! -r "$f" ]; then
		log "deferred: $f not readable"
		return
	fi
	n=0
	while IFS= read -r line; do
		n=$((n + 1))
		[ "$n" -le 40 ] && log "deferred: $line"
	done < "$f"
	if [ "$n" -eq 0 ]; then
		log "deferred: none"
	elif [ "$n" -gt 40 ]; then
		log "deferred: ($n in total, first 40 shown)"
	fi
}

# --- LED diagnostic code ---------------------------------------------------- Reference encoder/decoder:
# tools/led_code.py. The block between the BEGIN/END markers must give the same result as tools/led_code.py on the same
# sysfs tree. The block only reads sysfs/debugfs/configfs and sets LC_* variables; it needs R and log, nothing else.
# BEGIN ledcode
LC_TAB=$(printf '\t')
LC_GADGET=$R/config/usb_gadget/qkx
# Flags 1-11, in order (flag 12 is the UDC).
LC_FLAG_DEVS="80860000.memory 18200000.rsc 18200000.rsc:clock-controller
18200000.rsc:regulators-0 18200000.rsc:bcm-voter 100000.clock-controller
16e0000.interconnect 88e3000.phy a6f8800.usb a600000.usb 88e8000.phy"
# Index table: index, device name, DT path prefix.
LC_TABLE="01 80860000.memory /reserved-memory/memory@80860000
02 18200000.rsc /soc@0/rsc@18200000
03 18200000.rsc:clock-controller /soc@0/rsc@18200000/clock-controller
04 18200000.rsc:regulators-0 /soc@0/rsc@18200000/regulators-0
05 18200000.rsc:regulators-1 /soc@0/rsc@18200000/regulators-1
06 18200000.rsc:bcm-voter /soc@0/rsc@18200000/bcm-voter
07 100000.clock-controller /soc@0/clock-controller@100000
08 1500000.interconnect /soc@0/interconnect@1500000
09 1620000.interconnect /soc@0/interconnect@1620000
10 163d000.interconnect /soc@0/interconnect@163d000
11 16e0000.interconnect /soc@0/interconnect@16e0000
12 90c0000.interconnect /soc@0/interconnect@90c0000
13 9100000.interconnect /soc@0/interconnect@9100000
14 88e3000.phy /soc@0/phy@88e3000
15 a6f8800.usb /soc@0/usb@a6f8800
16 a600000.usb /soc@0/usb@a6f8800/usb@a600000
17 88e8000.phy /soc@0/phy@88e8000
18 fan /fan
19 f100000.pinctrl /soc@0/pinctrl@f100000
20 b220000.interrupt-controller /soc@0/interrupt-controller@b220000
21 c440000.spmi /soc@0/spmi@c440000
22 c440000.spmi:pmic@4:gpio@c000 /soc@0/spmi@c440000/pmic@4/gpio@c000
23 c440000.spmi:pmic@5:pwm /soc@0/spmi@c440000/pmic@5/pwm
24 c263000.thermal-sensor /soc@0/thermal-sensor@c263000
25 c265000.thermal-sensor /soc@0/thermal-sensor@c265000
26 17c10000.watchdog /soc@0/watchdog@17c10000
27 9ba04000.ramoops /reserved-memory/ramoops@9ba04000
28 psci /psci"

# lc_lookup name|path KEY: LC_IDX = table index of the device name (exact) or of the
# longest DT path prefix (KEY equal to it or below it); 99 if none.
lc_lookup() {
	LC_IDX=99
	lc_best=0
	lc_mode=$1
	lc_key=$2
	set -- $LC_TABLE
	while [ $# -ge 3 ]; do
		if [ "$lc_mode" = name ]; then
			if [ "$lc_key" = "$2" ]; then LC_IDX=$1; return; fi
		else
			case $lc_key in
			"$3"|"$3"/*) if [ ${#3} -gt $lc_best ]; then lc_best=${#3}; LC_IDX=$1; fi ;;
			esac
		fi
		shift 3
	done
}

# lc_reason TEXT (after the TAB): LC_C reason category, LC_SS supplier index (00 none).
# The kernel stores "<driver or bus>: <message>" (dd.c:235), so drop a first "word: ".
lc_reason() {
	lc_t=$1
	case $lc_t in
	*": "*)
		case ${lc_t%%": "*} in
		*" "*) ;;
		*) lc_t=${lc_t#*": "} ;;
		esac
		;;
	esac
	LC_SS=00
	case $lc_t in
	'') LC_C=0 ;;
	"wait for supplier "*) LC_C=1; lc_lookup path "${lc_t#wait for supplier }"; LC_SS=$LC_IDX ;;
	"supplier "*" not ready")
		LC_C=2
		lc_t=${lc_t#supplier }
		lc_lookup name "${lc_t% not ready}"
		LC_SS=$LC_IDX
		;;
	*regulator*|*supply*) LC_C=3 ;;
	*clk*|*clock*) LC_C=4 ;;
	*phy*|*PHY*) LC_C=5 ;;
	*interconnect*|*icc*|*path*|*bandwidth*) LC_C=6 ;;
	*domain*) LC_C=7 ;;
	*"Command DB"*|*cmd*|*rpmh*) LC_C=8 ;;
	*) LC_C=9 ;;
	esac
}

# F9 sources (USB controller state). LC_RD is the regdump text to
# parse: the copy usb_diag made (outside this block), or empty. Never any other dwc3
# debugfs file (some write debug-mux registers on read).
LC_IRQF=$R/proc/interrupts
LC_UDCD=$R/sys/class/udc/a600000.usb
LC_RD=

# lc_hex VALUE: LC_H = VALUE if it is 0x and 1..8 hex digits, else empty.
lc_hex() {
	LC_H=
	case $1 in
	0x*)
		lc_h=${1#0x}
		case $lc_h in ''|*[!0-9a-fA-F]*) return ;; esac
		[ ${#lc_h} -le 8 ] && LC_H=$1
		;;
	esac
}

# lc_word STRING: LC_W = one log token: na if empty, not_attached, the string if it is
# only [A-Za-z-], otherwise other.
lc_word() {
	case $1 in
	'') LC_W=na ;;
	"not attached") LC_W=not_attached ;;
	*[!A-Za-z-]*) LC_W=other ;;
	*) LC_W=$1 ;;
	esac
}

# lc_usb: LC_USB = F9 (3 digits), LC_USBLINE = the usbdiag summary
# (== tools/led_code.py usb_fields()). Read-only: /proc/interrupts, the UDC's state and
# current_speed, and the regdump copy in LC_RD.
lc_usb() {
	# IRQ count: first /proc/interrupts line whose last token is "dwc3": sum of the numeric
	# tokens after the IRQ label (the per-CPU counts), each and the sum capped at 99999999.
	LC_IRQ=
	if [ -r "$LC_IRQF" ]; then
		while IFS= read -r lc_l || [ -n "$lc_l" ]; do
			set -f
			set -- $lc_l
			set +f
			[ $# -ge 2 ] || continue
			shift
			lc_s=0
			lc_num=1
			lc_z=
			for lc_x in "$@"; do
				lc_z=$lc_x
				[ -n "$lc_num" ] || continue
				case $lc_x in
				*[!0-9]*) lc_num= ;;
				*)
					while :; do case $lc_x in 0?*) lc_x=${lc_x#0} ;; *) break ;; esac; done
					[ ${#lc_x} -gt 8 ] && lc_x=99999999
					lc_s=$((lc_s + lc_x))
					[ $lc_s -gt 99999999 ] && lc_s=99999999
					;;
				esac
			done
			if [ "$lc_z" = dwc3 ]; then LC_IRQ=$lc_s; break; fi
		done < "$LC_IRQF"
	fi
	if [ -z "$LC_IRQ" ]; then lc_a=9
	elif [ "$LC_IRQ" -eq 0 ]; then lc_a=0
	elif [ "$LC_IRQ" -lt 10 ]; then lc_a=1
	elif [ "$LC_IRQ" -lt 1000 ]; then lc_a=2
	else lc_a=3
	fi
	# UDC state and speed.
	lc_st=
	read -r lc_st 2>/dev/null < "$LC_UDCD/state"
	case $lc_st in
	"not attached"|attached|powered) lc_b=0 ;;
	default) lc_b=1 ;;
	addressed) lc_b=2 ;;
	configured) lc_b=3 ;;
	suspended) lc_b=4 ;;
	*) lc_b=9 ;;
	esac
	lc_word "$lc_st"
	LC_USBLINE="irq=${LC_IRQ:-na} state=$LC_W"
	lc_st=
	read -r lc_st 2>/dev/null < "$LC_UDCD/current_speed"
	lc_word "$lc_st"
	LC_USBLINE="$LC_USBLINE speed=$LC_W"
	# Regdump lines "NAME = 0x%08x" (debugfs_print_regs32); the first valid value per name counts.
	lc_r1= lc_r2= lc_r3= lc_r4= lc_r5= lc_r6= lc_r7= lc_r8= lc_r9= lc_r10=
	if [ -n "$LC_RD" ] && [ -r "$LC_RD" ]; then
		while IFS= read -r lc_l || [ -n "$lc_l" ]; do
			case $lc_l in *" = "*) ;; *) continue ;; esac
			lc_hex "${lc_l#* = }"
			[ -n "$LC_H" ] || continue
			case ${lc_l%% = *} in
			GSTS) lc_r1=${lc_r1:-$LC_H} ;;
			GBUSERRADDR0) lc_r2=${lc_r2:-$LC_H} ;;
			GBUSERRADDR1) lc_r3=${lc_r3:-$LC_H} ;;
			"GEVNTADRLO(0)") lc_r4=${lc_r4:-$LC_H} ;;
			"GEVNTADRHI(0)") lc_r5=${lc_r5:-$LC_H} ;;
			"GEVNTSIZ(0)") lc_r6=${lc_r6:-$LC_H} ;;
			"GEVNTCOUNT(0)") lc_r7=${lc_r7:-$LC_H} ;;
			DCTL) lc_r8=${lc_r8:-$LC_H} ;;
			DEVTEN) lc_r9=${lc_r9:-$LC_H} ;;
			DSTS) lc_r10=${lc_r10:-$LC_H} ;;
			esac
		done < "$LC_RD"
	fi
	# F9.3: GEVNTCOUNT(0) & 0xfffc != 0 -> +1; GSTS bit 4 (BUS_ERR_ADDR_VLD) -> +2. The
	# values are checked hex (lc_hex), so the arithmetic only ever sees 0x[0-9a-f]{1,8}.
	if [ -n "$lc_r1" ] && [ -n "$lc_r7" ]; then
		lc_c=$(( ($lc_r7 & 0xfffc) != 0 ))
		lc_c=$((lc_c + 2 * (($lc_r1 >> 4) & 1)))
	else
		lc_c=9
	fi
	LC_USB=$lc_a$lc_b$lc_c
	LC_USBLINE="$LC_USBLINE GSTS=${lc_r1:-na} BUSERR=${lc_r3:-na}:${lc_r2:-na} EVADR=${lc_r5:-na}:${lc_r4:-na}"
	LC_USBLINE="$LC_USBLINE EVSIZ=${lc_r6:-na} EVCNT=${lc_r7:-na} DCTL=${lc_r8:-na} DEVTEN=${lc_r9:-na}"
	LC_USBLINE="$LC_USBLINE DSTS=${lc_r10:-na} f9=$LC_USB"
}

# lc_collect PATH UPTIME: the fields. Read-only: platform device and driver links, the
# gadget's UDC attribute, /sys/class/udc and debugfs devices_deferred (mounted read-only
# by diag_deferred), plus lc_usb's sources. LC_PATH LC_FLAGS LC_NDEF LC_ENT
# ("DD.C.SS ..."), LC_UP, LC_DRV, LC_USB, LC_USBLINE.
lc_collect() {
	LC_PATH=$1
	LC_UP=$2
	case $LC_UP in ''|*[!0-9]*|???????*) LC_UP=999 ;; esac
	while :; do case $LC_UP in 0?*) LC_UP=${LC_UP#0} ;; *) break ;; esac; done
	[ "$LC_UP" -gt 999 ] && LC_UP=999
	lc_p=$R/sys/bus/platform/devices
	LC_FLAGS=
	LC_DRV=
	for lc_n in $LC_FLAG_DEVS; do
		if [ -e "$lc_p/$lc_n/driver" ]; then
			LC_FLAGS=${LC_FLAGS}G
			lc_d=$(readlink "$lc_p/$lc_n/driver" 2>/dev/null)
			lc_d=${lc_d##*/}
			LC_DRV="$LC_DRV $lc_n=${lc_d:-?}"
		elif [ -e "$lc_p/$lc_n" ]; then
			LC_FLAGS=${LC_FLAGS}B
			LC_DRV="$LC_DRV $lc_n=-"
		else
			LC_FLAGS=${LC_FLAGS}R
		fi
	done
	lc_u=
	read -r lc_u 2>/dev/null < "$LC_GADGET/UDC"
	if [ -n "$lc_u" ]; then
		LC_FLAGS=${LC_FLAGS}G
	else
		lc_f=R
		for lc_d in "$R"/sys/class/udc/*; do
			[ -e "$lc_d" ] && lc_f=B && break
		done
		LC_FLAGS=$LC_FLAGS$lc_f
	fi
	lc_f=$R/sys/kernel/debug/devices_deferred
	LC_NDEF=99
	LC_ENT=
	if [ -r "$lc_f" ]; then
		lc_n=0
		while IFS= read -r lc_l || [ -n "$lc_l" ]; do
			lc_n=$((lc_n + 1))
			[ $lc_n -le 3 ] || continue
			case $lc_l in
			*"$LC_TAB"*) lc_r=${lc_l#*"$LC_TAB"} ;;
			*) lc_r= ;;
			esac
			lc_lookup name "${lc_l%%"$LC_TAB"*}"
			lc_dd=$LC_IDX
			lc_reason "$lc_r"
			LC_ENT="$LC_ENT $lc_dd.$LC_C.$LC_SS"
		done < "$lc_f"
		[ $lc_n -gt 98 ] && lc_n=98
		LC_NDEF=$lc_n
	fi
	LC_ENT=${LC_ENT# }
	lc_usb
}

lc_sym() { LC_TL="$LC_TL $1:$2:$3"; LC_MS=$((LC_MS + $2 + $3)); }

# lc_digits COLOUR VALUE WIDTH: VALUE as WIDTH decimal digits (zero-padded, last WIDTH
# kept); adds each digit to LC_SUM.
lc_digits() {
	lc_v=$2
	while [ ${#lc_v} -lt "$3" ]; do lc_v=0$lc_v; done
	while [ ${#lc_v} -gt "$3" ]; do lc_v=${lc_v#?}; done
	while [ -n "$lc_v" ]; do
		lc_x=${lc_v%"${lc_v#?}"}
		lc_v=${lc_v#?}
		LC_SUM=$((LC_SUM + lc_x))
		if [ "$lc_x" = 0 ]; then
			lc_sym "$1" 1000 250
		else
			lc_k=0
			while [ $lc_k -lt "$lc_x" ]; do lc_sym "$1" 250 250; lc_k=$((lc_k + 1)); done
		fi
		lc_sym dark 0 750
	done
}

# lc_encode: LC_TL = one cycle as "colour:on_ms:off_ms ..." (== tools/led_code.py
# timeline_str(encode(...))), LC_MS its length, LC_CS the checksum, LC_LINE the log line.
lc_encode() {
	LC_TL=
	LC_MS=0
	LC_SUM=0
	lc_sym white 2000 1500
	lc_digits red "$LC_PATH" 1
	lc_sym white 250 1000
	lc_v=$LC_FLAGS
	while [ -n "$lc_v" ]; do
		case $lc_v in
		G*) lc_sym green 400 400; LC_SUM=$((LC_SUM + 1)) ;;
		B*) lc_sym blue 400 400; LC_SUM=$((LC_SUM + 2)) ;;
		*) lc_sym red 400 400 ;;
		esac
		lc_v=${lc_v#?}
	done
	lc_sym white 250 1000
	lc_digits blue "$LC_NDEF" 2
	lc_sym white 250 1000
	lc_d=
	lc_i=0
	for lc_e in $LC_ENT 00.0.00 00.0.00 00.0.00; do
		[ $lc_i -lt 3 ] || break
		lc_i=$((lc_i + 1))
		lc_ee=${lc_e#*.}
		lc_digits green "${lc_e%%.*}" 2
		lc_digits red "${lc_ee%%.*}" 1
		lc_digits blue "${lc_ee#*.}" 2
		lc_sym white 250 1000
		lc_d="$lc_d,$lc_e"
	done
	lc_digits green "$LC_UP" 3
	lc_sym white 250 1000
	lc_digits blue "$LC_USB" 3
	lc_sym white 250 1000
	LC_CS=$((LC_SUM % 10))
	lc_digits red "$LC_CS" 1
	lc_sym dark 0 3000
	LC_TL=${LC_TL# }
	LC_LINE="ledcode v2 path=$LC_PATH flags=$LC_FLAGS ndef=$LC_NDEF d=${lc_d#,} up=$LC_UP usb=$LC_USB sum=$LC_CS"
}
# END ledcode

# --- LED code player ------------------------------------------------------------------
# Runs as its own background process (like led_worker), so a slow or stuck LED write can
# never delay a reset: the caller (ledcode_then_reset) waits for it with a hard limit.
# Writes only brightness, trigger and multi_intensity of the LEDs led_scan picks (single
# red/green/blue, or one multicolour LED), best-effort. led_worker pauses while this
# process (PID in /tmp/oqvr/led-code.pid) is alive and re-applies the stage afterwards.
lc_w() { if echo "$2" 2>/dev/null > "$1"; then LC_OK=1; else LED_ERR=1; fi; }

# lc_sleep MS (test mode may divide by OQVR_TEST_LEDCODE_DIV; the shell's sleep is a
# builtin and takes fractions).
lc_sleep() {
	lc_us=$(($1 * 1000 / LC_DIV))
	lc_fr=$((lc_us % 1000000 + 1000000))
	sleep "$((lc_us / 1000000)).${lc_fr#1}"
}

lc_br() { led_max "$1"; LC_BR=$LEDCODE_BRIGHT; [ "$LED_MAX" -lt "$LC_BR" ] && LC_BR=$LED_MAX; }

# usb_diag (player only, after diag_deferred mounted debugfs read-only): the one read of the dwc3 debugfs
# regdump per boot, never any other dwc3 debugfs file. The read takes a runtime-PM reference in the
# kernel, so it runs in a background cat that copies the file to /tmp/oqvr/boot-regdump/copy; this process waits
# at most LC_RD_WAIT s and otherwise abandons it. The first caller reads (mkdir lock); a later player
# reuses the result. UD_STATE: ok | missing | timeout | error (| busy: another player is
# still reading). LC_RD: the copy to parse if ok, else empty.
usb_diag() {
	ud_d=$R/tmp/oqvr/boot-regdump
	ud_src=$R/sys/kernel/debug/usb/a600000.usb/regdump
	if mkdir "$ud_d" 2>/dev/null; then
		if [ ! -e "$ud_src" ]; then
			UD_STATE=missing
		else
			(cat "$ud_src" 2>/dev/null > "$ud_d/copy"; echo $? 2>/dev/null > "$ud_d/rc") &
			ud_pid=$!
			ud_i=0
			while [ ! -s "$ud_d/rc" ] && [ $ud_i -lt $((LC_RD_WAIT * 10)) ]; do
				lc_sleep 100
				ud_i=$((ud_i + 1))
			done
			ud_rc=
			read -r ud_rc 2>/dev/null < "$ud_d/rc"
			case $ud_rc in
			0) UD_STATE=ok ;;
			'') UD_STATE=timeout; kill -9 "$ud_pid" 2>/dev/null ;;
			*) UD_STATE=error ;;
			esac
		fi
		echo "$UD_STATE" 2>/dev/null > "$ud_d/state"
	else
		ud_i=0
		while [ ! -s "$ud_d/state" ] && [ $ud_i -lt $((LC_RD_WAIT * 10 + 10)) ]; do
			lc_sleep 100
			ud_i=$((ud_i + 1))
		done
		UD_STATE=
		read -r UD_STATE 2>/dev/null < "$ud_d/state"
		UD_STATE=${UD_STATE:-busy}
	fi
	LC_RD=
	[ "$UD_STATE" = ok ] && LC_RD=$ud_d/copy
}

# Returns 1 if there is no usable LED, 2 if every setup write failed.
lc_led_setup() {
	led_scan
	LC_SR=
	LC_SG=
	LC_SB=
	LC_OK=
	LED_ERR=
	if [ -n "$LED_MC" ]; then
		lc_br "$LED_MC"
		LC_BR_MC=$LC_BR
		lc_w "$LED_MC/trigger" none
		lc_w "$LED_MC/brightness" 0
	elif [ -n "$LED_RED$LED_GREEN$LED_BLUE" ]; then
		# White may have set blue solid (trigger none): the worker kept blue's own trigger.
		[ -n "$LC_BLUE_TRIG" ] || read -r LC_BLUE_TRIG 2>/dev/null < "$R/tmp/oqvr/led-blue"
		if [ -z "$LC_BLUE_TRIG" ] && [ -n "$LED_BLUE" ]; then
			lc_l=
			read -r lc_l 2>/dev/null < "$LED_BLUE/trigger"
			case $lc_l in
			*"["*"]"*) lc_l=${lc_l#*\[}; LC_BLUE_TRIG=${lc_l%%\]*} ;;
			esac
		fi
		for lc_d in $LED_RED $LED_GREEN $LED_BLUE; do
			lc_w "$lc_d/trigger" none
			lc_w "$lc_d/brightness" 0
		done
		[ -n "$LED_RED" ] && { lc_br "$LED_RED"; LC_BR_R=$LC_BR; }
		[ -n "$LED_GREEN" ] && { lc_br "$LED_GREEN"; LC_BR_G=$LC_BR; }
		[ -n "$LED_BLUE" ] && { lc_br "$LED_BLUE"; LC_BR_B=$LC_BR; }
	else
		return 1
	fi
	[ -n "$LC_OK" ] || return 2
}

# lc_set COLOUR (white red green blue dark)
lc_set() {
	case $1 in
	white) lc_r=1 lc_g=1 lc_b=1 ;;
	red) lc_r=1 lc_g=0 lc_b=0 ;;
	green) lc_r=0 lc_g=1 lc_b=0 ;;
	blue) lc_r=0 lc_g=0 lc_b=1 ;;
	*) lc_r=0 lc_g=0 lc_b=0 ;;
	esac
	if [ -n "$LED_MC" ]; then
		if [ "$1" != dark ]; then
			lc_v=
			for lc_c in $LED_MC_IDX; do
				case $lc_c in
				red) lc_v="$lc_v $((lc_r * LC_BR_MC))" ;;
				green) lc_v="$lc_v $((lc_g * LC_BR_MC))" ;;
				blue) lc_v="$lc_v $((lc_b * LC_BR_MC))" ;;
				*) lc_v="$lc_v 0" ;;
				esac
			done
			lc_w "$LED_MC/multi_intensity" "${lc_v# }"
		fi
		lc_w "$LED_MC/brightness" $(((lc_r | lc_g | lc_b) * LC_BR_MC))
		return
	fi
	if [ -n "$LED_RED" ] && [ "$lc_r" != "$LC_SR" ]; then lc_w "$LED_RED/brightness" $((lc_r * LC_BR_R)); LC_SR=$lc_r; fi
	if [ -n "$LED_GREEN" ] && [ "$lc_g" != "$LC_SG" ]; then lc_w "$LED_GREEN/brightness" $((lc_g * LC_BR_G)); LC_SG=$lc_g; fi
	if [ -n "$LED_BLUE" ] && [ "$lc_b" != "$LC_SB" ]; then lc_w "$LED_BLUE/brightness" $((lc_b * LC_BR_B)); LC_SB=$lc_b; fi
}

# LEDs dark, blue's trigger (the kernel's heartbeat) restored; led_worker re-applies
# the stage to red/green once this process is gone or idle.
lc_handback() {
	lc_set dark
	if [ -n "$LED_BLUE" ] && [ -z "$LED_MC" ] && [ -n "$LC_BLUE_TRIG" ] && [ "$LC_BLUE_TRIG" != none ]; then
		lc_w "$LED_BLUE/trigger" "$LC_BLUE_TRIG"
	fi
}

# lc_cycle: play LC_TL once. Returns 1 at the next symbol once a return to Android is under way
# (/tmp/oqvr/boot-warm.lock), so the return gets the LEDs back within one symbol.
lc_cycle() {
	for lc_s in $LC_TL; do
		if [ -d "$R/tmp/oqvr/boot-warm.lock" ]; then return 1; fi
		lc_c=${lc_s%%:*}
		lc_x=${lc_s#*:}
		if [ "${lc_x%%:*}" -gt 0 ]; then
			lc_set "$lc_c"
			lc_sleep "${lc_x%%:*}"
			lc_set dark
		fi
		lc_sleep "${lc_x#*:}"
	done
}

# ledcode_player PATH CYCLES. The caller writes "starting" to /tmp/oqvr/led-code.pid before the fork and the new
# PID right after it (the LED worker pauses while that process lives).
ledcode_player() {
	uptime_s
	diag_deferred
	usb_diag
	lc_collect "$1" "$INIT_UP"
	lc_encode
	uptime_s
	log "$LC_LINE"
	# One-line USB summary, also kept in /tmp/oqvr/boot-usbdiag for a later shell.
	log "usbdiag: t=$UP $LC_USBLINE regdump=$UD_STATE"
	echo "t=$UP path=$1 $LC_USBLINE regdump=$UD_STATE" 2>/dev/null >> "$R/tmp/oqvr/boot-usbdiag"
	log "ledcode drivers:${LC_DRV:- none}"
	log "ledcode: cycle $((LC_MS / 1000)).$(((LC_MS % 1000) / 100)) s, cycles ${2}"
	LC_ME=
	lc_i=0
	while [ $lc_i -lt 30 ]; do
		read -r LC_ME 2>/dev/null < "$R/tmp/oqvr/led-code.pid"
		case $LC_ME in [1-9]*) break ;; esac
		LC_ME=
		sleep 0.1
		lc_i=$((lc_i + 1))
	done
	if [ -d "$R/tmp/oqvr/boot-warm.lock" ]; then
		log "ledcode: a return is under way; not played"
		return
	fi
	lc_led_setup
	case $? in
	1) log "ledcode: no red/green/blue LED; not played"; return ;;
	2) log "ledcode: every LED write failed; not played"; return ;;
	esac
	LC_BLUE_TRIG=${LC_BLUE_TRIG:-none}
	# Cut short by the handover: the LEDs go back first.
	[ -z "$LC_BESIDE" ] || trap 'lc_handback; exit 0' TERM
	log "ledcode: playing on red=${LED_RED##*/} green=${LED_GREEN##*/} blue=${LED_BLUE##*/} multicolor=${LED_MC##*/} (blue trigger ${LC_BLUE_TRIG})"
	lc_sleep 1000
	lc_k=0
	while [ $lc_k -lt "$2" ]; do
		if ! lc_cycle; then
			lc_handback
			uptime_s
			log "ledcode: return under way; stopped in cycle $((lc_k + 1)), LEDs handed back"
			return
		fi
		lc_k=$((lc_k + 1))
	done
	lc_handback
	uptime_s
	log "ledcode: $lc_k cycle(s) done, LEDs handed back"
}


# ledcode_start PATH: play the code in the background (lc_pid). LC_BESIDE=1: the boot goes on meanwhile.
lc_pid=
LC_BESIDE=
ledcode_start() {
	echo starting 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
	ledcode_player "$1" "$LEDCODE_CYCLES" &
	lc_pid=$!
	echo "$lc_pid" 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
}

# ledcode_wait PATH: play it and wait for it with a hard limit: until the player exits or LEDCODE_MAX s after the start,
# whichever comes first.
ledcode_wait() {
	uptime_s
	lc_t0=$UP
	ledcode_start "$1"
	log "ledcode: player $lc_pid (path $1); waiting for it until uptime $((lc_t0 + LEDCODE_MAX))s at the latest"
	lc_n=0
	while kill -0 "$lc_pid" 2>/dev/null; do
		uptime_s
		init_alive
		if [ "$UP" -ge $((lc_t0 + LEDCODE_MAX)) ]; then
			log "ledcode: time limit (${LEDCODE_MAX}s) reached"
			kill "$lc_pid" 2>/dev/null
			break
		fi
		# Coarse backstop if uptime stopped advancing: each pass sleeps >= 0.5 s.
		[ $lc_n -ge $((LEDCODE_MAX * 2)) ] && { kill "$lc_pid" 2>/dev/null; break; }
		lc_n=$((lc_n + 1))
		sleep 0.5
	done
	echo 0 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
}

uptime_s
INIT_UP=$UP
log "reached $(uname -r): stage 1"
# This boot's identity, for whoever reads the log Linux leaves in RAM after the return (the app's report, a PC's
# session tools): the kernel's boot id and the tag of the launch that started this boot (launch_id in the user's
# settings: 32 lowercase hex digits the app makes anew for every launch; `none` without a valid one). The line goes
# to the kernel log at the error level (so the pstore console keeps it) and to pmsg; the tag stays in
# /tmp/oqvr/launch-id for the return's marker. The bootloader can put an earlier session's log back after a reset it
# does not treat as warm: a reader that finds only another launch's tag knows the log is not this launch's.
LAUNCH_ID=none
li=
read -r li 2>/dev/null < "$R/etc/oqvr/user/launch_id"
case $li in
????????????????????????????????) case $li in *[!0-9a-f]*) ;; *) LAUNCH_ID=$li ;; esac ;;
esac
echo "$LAUNCH_ID" 2>/dev/null > "$R/tmp/oqvr/launch-id"
bid=
read -r bid 2>/dev/null < "$R/proc/sys/kernel/random/boot_id"
case $bid in ''|*[!0-9a-f-]*) bid=no-boot-id ;; esac
logk "OQVR-BOOT-ID $bid launch=$LAUNCH_ID"
pmsg_put "OQVR-BOOT-ID $bid launch=$LAUNCH_ID"
# LED code time divisor: 1 on the device; test mode only may speed the code up.
LC_DIV=1
if [ -n "$R" ] && to_num "$OQVR_TEST_LEDCODE_DIV" && [ "$NUM" -ge 1 ] && [ "$NUM" -le 1000 ]; then
	LC_DIV=$NUM
fi
led_stage red
SVC_PIDS=
svc_start led
svc_start klog
svc_start screen
svc_start monitor

# The mode: oqvr_boot_deadman= on the command line = a host drives this boot (stage 2 runs the dead-man and loads
# no module group of its own); without it the headset runs on its own.
MODE=autonomous
grep -q 'oqvr_boot_deadman=' "$R/proc/cmdline" 2>/dev/null && MODE=host
echo "$MODE" > "$R/tmp/oqvr/boot-mode"
stage init ok "mode=$MODE release=$(uname -r)"

# The USB shell, for stage 2 (/tmp/oqvr/usb-shell). Open unless oqvr_boot_console= is on the command line: then a
# login (root and the password whose hash the user set; until then root is locked). Any value means a login, so a
# misspelt word never opens the shell. The user's switch, off by default (autonomous boots that carry the user's
# settings only; they arrive with the initramfs, in /etc/oqvr/user): the shell only if usb_shell reads `on`. An app
# launch names the settings in the handoff's manifest (user_bundle): if they were expected but are missing, or the
# initramfs did not unpack, the switch cannot be read and the shell stays off. The way back to Android (the power
# key, the return request, the monitor, the watchdog) and the logs (pstore) never depend on it.
CONSOLE=/bin/sh
WITHOUT_APP=
set -f
for arg in $(cat "$R/proc/cmdline" 2>/dev/null); do
	case $arg in oqvr_boot_console=*) CONSOLE=/bin/login; [ "$arg" = oqvr_boot_console=login ] || log "unknown $arg: login" ;;
	oqvr_system=?*) WITHOUT_APP=1 ;; esac
done
set +f
USB_SHELL="on $CONSOLE"
USER_EXPECTED=
[ "$MODE" = autonomous ] && grep -q '"user_bundle"' "$R/sys/kernel/quest2_handoff/manifest" 2>/dev/null && USER_EXPECTED=1
if [ -n "$USER_EXPECTED" ] && { [ ! -d "$R/etc/oqvr/user" ] || dmesg 2>/dev/null | grep -q 'Initramfs unpacking failed'; }; then
	USB_SHELL="off the launch's user settings did not arrive (/etc/oqvr/user missing or the initramfs did not unpack)"
elif [ -n "$WITHOUT_APP" ]; then
	USB_SHELL="off until the settings are read (a start without the app)"
elif [ "$MODE" = autonomous ] && [ -d "$R/etc/oqvr/user" ]; then
	us=
	read -r us 2>/dev/null < "$R/etc/oqvr/user/usb_shell"
	[ "$us" = on ] || USB_SHELL="off the user's setting (/etc/oqvr/user/usb_shell)"
fi
echo "$USB_SHELL" > "$R/tmp/oqvr/usb-shell"
log "USB shell for stage 2: $USB_SHELL"

# The syncboss MCU's beacon command form for this boot, `legacy` or `enable`, into /tmp/oqvr/beacon_form. It comes
# from the launch's setting `beacon` in the user's settings, which the app picks from the Quest OS build it launched
# from: that build's MCU firmware stays on the MCU across the jump, and newer firmware takes a different beacon
# command. This is the only reader of the setting: oqvr-ctrllink and the runtime's controller driver read
# /tmp/oqvr/beacon_form. No setting, or any other word in it, is `legacy`: on newer firmware that form starts no beacon
# (no controllers, said in the stage line and the report), while the newer form would be a different command to older
# firmware.
# beacon_kernel FORM: the one place the form goes to the kernel's syncboss driver (its parameter oqvr_beacon_form, set
# once, read at each stream start, so before any program opens the MCU; the driver runs its time sync pulses only
# with `enable`). A kernel without the parameter, or a refused write, leaves it unset, which the driver treats as
# legacy. Returns the outcome in BKW.
beacon_kernel() {
	bk=$R/sys/module/quest2_syncboss/parameters/oqvr_beacon_form
	if [ ! -f "$bk" ]; then
		BKW="kernel: no form parameter"
		return 0
	fi
	# writes: the syncboss driver's beacon form parameter (legacy or enable, set once; no hardware access)
	if echo "$1" 2>/dev/null > "$bk"; then BKW="kernel: $1"; else BKW="kernel: write refused (stays legacy)"; fi
}
BKW=
BEACON=legacy
bw=
read -r bw 2>/dev/null < "$R/etc/oqvr/user/beacon"
case $bw in
legacy|enable) BEACON=$bw bwhy="the launch's setting" ;;
'') bwhy="no setting in this launch: the default" ;;
*) bwhy="the setting names no form: the default" ;;
esac
# writes: one line in RAM (/tmp/oqvr/beacon_form)
echo "$BEACON" 2>/dev/null > "$R/tmp/oqvr/beacon_form"
beacon_kernel "$BEACON"
stage beacon ok "$BEACON ($bwhy; $BKW)"

# The USB gadget, bound to the UDC (stage 2 brings its network up).
udc=
if [ -n "$PROTO" ]; then
	log "prototype: no USB gadget"
else
	g=$R/config/usb_gadget/qkx
	# How packets go over the cable: NCM puts several into one transfer, ECM one. The launch's setting usb_net=ecm, or a
	# kernel without NCM: ECM.
	net=ncm
	un=
	read -r un 2>/dev/null < "$R/etc/oqvr/user/usb_net"
	[ "$un" != ecm ] || net=ecm
	# writes: the USB gadget (configfs): one network function, fixed MACs (they keep the host interface name stable)
	mkdir -p "$g/strings/0x409" "$g/configs/c.1/strings/0x409" "$g/functions"
	mkdir "$g/functions/$net.usb0" 2>/dev/null || { net=ecm; mkdir "$g/functions/ecm.usb0"; }
	echo 0x1d6b > "$g/idVendor"
	echo 0x0105 > "$g/idProduct"
	echo QKX-RAM > "$g/strings/0x409/serialnumber"
	echo OQVR > "$g/strings/0x409/manufacturer"
	echo Linux > "$g/strings/0x409/product"
	echo "$net" | tr a-z A-Z > "$g/configs/c.1/strings/0x409/configuration"
	echo 250 > "$g/configs/c.1/MaxPower"
	echo 02:51:4b:58:00:02 > "$g/functions/$net.usb0/dev_addr"
	echo 02:51:4b:58:00:01 > "$g/functions/$net.usb0/host_addr"
	ln -s "$g/functions/$net.usb0" "$g/configs/c.1/$net.usb0"

	uptime_s
	udc_deadline=$((UP + UDC_WAIT))
	log "waiting up to ${UDC_WAIT}s for a UDC"
	udc_list
	log "udc: ${UDCS:-none}"
	n=0
	while :; do
		for c in "$R"/sys/class/udc/*; do
			[ -e "$c" ] || continue
			echo "${c##*/}" > "$g/UDC" && udc=$c && break 2
		done
		uptime_s
		init_alive
		[ "$UP" -ge "$udc_deadline" ] && break
		if [ $((n % 10)) -eq 0 ]; then
			udc_list
			log "waiting for UDC (udc: ${UDCS:-none})"
		fi
		n=$((n + 1))
		sleep 1
	done
	if [ -z "$udc" ]; then
		udc_list
		log "no UDC after ${UDC_WAIT}s (udc: ${UDCS:-none})"
		# The player logs the deferred probes (diag_deferred) and the code, then blinks it.
		if [ "$MODE" = autonomous ]; then
			# Running on its own the headset does not need USB (the display, the monitor and the power key are the
			# way back): the code plays beside the boot, which goes on at once without the gadget and the USB shell
			# (the handover ends the code; its line in the log has the same content).
			stage usb FAIL "no UDC after ${UDC_WAIT}s; autonomous: LED code and log, no USB link"
			LC_BESIDE=1
			ledcode_start 1
			log "ledcode: player $lc_pid; the boot goes on beside it"
		else
			stage usb FAIL "no UDC after ${UDC_WAIT}s"
			ledcode_wait 1
			fail "no UDC after ${UDC_WAIT}s"
		fi
	else
		echo "${udc##*/}" > "$R/tmp/oqvr/usb-udc"
		log "bound ${udc##*/} ($net)"
		stage usb bound "${udc##*/}"
		led_stage green
		# Keep the DWC3 glue device out of runtime suspend.
		echo on 2>/dev/null > "$udc/device/../power/control"
		# The driver handles a batch of transfers with interrupts off, and a transfer has ten packets with NCM. CPU 0 takes
		# the tracking's interrupts, and an edge of its clock that is read 30 us late is lost: another small core.
		irq=
		[ "$net" = ecm ] || irq=$(awk '$NF == "dwc3" { sub(":", "", $1); print $1 }' "$R/proc/interrupts" 2>/dev/null)
		# writes: the CPU of the USB controller's interrupt
		[ -z "$irq" ] || echo 2 2>/dev/null > "$R/proc/irq/$irq/smp_affinity_list" || log "the USB interrupt stays on CPU 0"
	fi
fi

# The trust chain: modules, gates, the root image, the app's files, the user's settings.
# In its own session with its output in a file, so that an insmod or a read that never comes back holds up neither this
# script nor the return: S1_STEP_MAX s without a new line of output is the return, with the last line as the reason.
s1_log=$R/tmp/oqvr/log/bringup.log
s1_rc=$R/tmp/oqvr/s1-bringup.rc
rm -f "$s1_rc"
: > "$s1_log"
setsid sh -c 'oqvr-init-bringup >> "$1" 2>&1; echo $? > "$2.new"; mv "$2.new" "$2"' sh "$s1_log" "$s1_rc" < /dev/null > /dev/null 2>&1 &
s1_pid=$!
uptime_s
s1_at=$UP
s1_up=
s1_was=
s1_n=0
while [ ! -e "$s1_rc" ]; do
	uptime_s
	if [ "$UP" != "$s1_up" ]; then
		s1_up=$UP
		init_alive
		s1_now=$(wc -c 2>/dev/null < "$s1_log")
		[ "$s1_now" = "$s1_was" ] || { s1_was=$s1_now; s1_at=$UP; s1_n=0; }
	fi
	# The passes (>= 0.1 s each): a coarse backstop if the uptime stopped advancing.
	if [ $((UP - s1_at)) -ge "$S1_STEP_MAX" ] || [ "$s1_n" -ge $((S1_STEP_MAX * 20)) ]; then
		s1_last=$(tail -n 1 "$s1_log" 2>/dev/null | cut -c 1-80)
		# What still runs of it loads no further module beside the return (a call stuck in the kernel stays).
		# writes: none (a signal to the bring-up's own session)
		kill -KILL -- "-$s1_pid" 2>/dev/null
		fail "bring-up stuck: nothing new for $((UP - s1_at))s (limit ${S1_STEP_MAX}s) after: ${s1_last:-its start}"
	fi
	s1_n=$((s1_n + 1))
	sleep 0.1
done
rc=
read -r rc 2>/dev/null < "$s1_rc"
rm -f "$s1_rc"
if [ "$rc" != 0 ]; then
	why=$(sed -n 's/^STAGE1_FAIL //p' "$s1_log" 2>/dev/null | tail -n 1)
	fail "${why:-oqvr-init-bringup rc=$rc}"
fi

# The handover. The stage-1 services go (stage 2 starts its own as units), then the petter's last pet and close.
# Not while the monitor returns to Android: that goes on to its end (its lock), and nothing starts stage 2.
if [ -d "$R/tmp/oqvr/boot-warm.lock" ]; then
	log "handover: a return to Android is under way ($(cat "$R/tmp/oqvr/boot-warm" 2>/dev/null)); no stage 2"
	while :; do uptime_s; init_alive; sleep 5; done
fi
uptime_s
init_alive
# The LED code's player, if one still plays (a boot without USB).
if [ -n "$lc_pid" ] && kill "$lc_pid" 2>/dev/null; then
	i=0
	while [ $i -lt 30 ] && kill -0 "$lc_pid" 2>/dev/null; do sleep 0.1; i=$((i + 1)); done
	kill -KILL "$lc_pid" 2>/dev/null
	echo 0 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
	log "ledcode: ended at the handover"
fi
for p in $SVC_PIDS; do
	# writes: none (signals to this init's own service sessions)
	kill -KILL -- "-$p" 2>/dev/null || kill -KILL "$p" 2>/dev/null
done
# A return that began between the look above and the kills was cut off with the monitor: done here, with its reason.
if [ -d "$R/tmp/oqvr/boot-warm.lock" ]; then
	ws=
	read -r ws 2>/dev/null < "$R/tmp/oqvr/boot-warm"
	rmdir "$R/tmp/oqvr/boot-warm.lock" 2>/dev/null
	exec oqvr-init-return "${ws:-the monitor, cut off at the handover}"
fi
wp=
read -r wp 2>/dev/null < "$R/tmp/oqvr/boot-wdt.pid"
: > "$R/tmp/oqvr/s1-handover"
i=0
while [ -n "$wp" ] && kill -0 "$wp" 2>/dev/null && [ "$i" -lt $((HANDOVER_WAIT * 10)) ]; do
	sleep 0.1
	i=$((i + 1))
done
if [ -n "$wp" ] && kill -0 "$wp" 2>/dev/null; then
	fail "the watchdog petter did not close the device within ${HANDOVER_WAIT}s"
fi
rm -f "$R/tmp/oqvr/s1-handover"
uptime_s
stage handover ok "$(cat "$R/tmp/oqvr/boot-wdt" 2>/dev/null); switch_root at ${UP}s"
if [ -n "$R" ]; then
	poweroff_cmd "/usr/bin/oqvr-return thermal-critical" "$R/proc"
	log "test mode: would move /dev /proc /sys /run /tmp into $NEWROOT and switch_root to /usr/lib/systemd/systemd"
	echo switch_root >> "$R/stubs.log"
	hold_forever
fi
umount /config 2>/dev/null
# /tmp goes along with its /tmp/oqvr link: the units systemd starts before its tmpfiles (the monitor, the kernel log,
# the LED, the dead-man) would otherwise make /tmp/oqvr a directory in a fresh /tmp, cut off from /run/oqvr.
moved=
for d in dev proc sys run tmp; do
	if ! mount --move "/$d" "$NEWROOT/$d"; then
		# The return needs /proc, /dev and the state: back with what moved already.
		for m in $moved; do mount --move "$NEWROOT/$m" "/$m"; done
		fail "move /$d into the root image"
	fi
	moved="$d $moved"
done
# From here on a critical trip runs stage 2's program (its sysctl.d says the same, once systemd has read it).
poweroff_cmd "/usr/bin/oqvr-return thermal-critical" "$NEWROOT/proc"
exec switch_root "$NEWROOT" /usr/lib/systemd/systemd
