#!/bin/busybox sh
# SPDX-License-Identifier: GPL-2.0-only
# Mainline init for the Meta Quest 2: a USB Ethernet (ECM) gadget + BusyBox telnet shell, with
# self-recovery: a boot with no USB controller resets through the hardware watchdog, a low or
# hot battery returns to Android, and the host dead-man is opt-in (oqvr_boot_deadman=).
#
# Derived from the initramfs init.sh of quest-kexec (https://github.com/Mac898/quest-kexec,
# a fork of https://github.com/YusufOzmen01/quest-kexec; GPL-2.0): same gadget, MACs, IPs,
# udhcpd and telnetd. Differences:
#   - no custom-OS assembly, no qkx-switch; /proc/qkx_bootdone use is guarded (absent
#     on mainline, so those calls do nothing there);
#   - UDC wait is UDC_WAIT (60) s of uptime, not 10 tries;
#   - the hardware watchdog stays on: a petter process holds qcom_wdt's /dev/watchdogN open
#     from the first line on and pets it every 10 s while the monitor runs (never the magic
#     'V'), so a hang of the kernel, the init or the monitor ends in Android (bark at 29 s:
#     panic and warm reset; else the bite at 30 s);
#   - no UDC (host mode): force_reset stops the petting (qcom_wdt has WDIOF_MAGICCLOSE and no
#     max_hw_heartbeat_ms, so nobody pets it any more) and the APSS WDT bites one timeout
#     (30 s on this DT) after the last pet. Autonomous mode: no reset (USB is not needed to run
#     on its own; the display, the monitor and the power key are the way back): the LED code is
#     played once (LEDCODE_CYCLES cycles, then the LEDs are handed back), a `stage usb FAIL` line
#     is logged, and the boot goes on without the USB gadget and shell (the bring-up, the sleep
#     key, the monitor and the watchdog petting as on any autonomous boot);
#   - a UDC the host never configures within USB_CFG_WAIT (120) s is logged but is not a
#     reset and plays no LED code: the device may be meant to run without a cable
#     (Wi-Fi + SSH), and a host plugged in later still gets the telnet shell;
#   - heartbeat dead-man, off unless oqvr_boot_deadman=SECONDS is on the cmdline (clamped to
#     120..3600; a malformed value means 600): then it resets that many seconds after
#     the last heartbeat, i.e. after the last time the host ran `tools/dev heartbeat`,
#     which writes the target's uptime into /tmp/oqvr/boot-heartbeat. Before the first
#     heartbeat it counts from boot. It is for host-driven sessions that want the
#     device to reset itself when the host goes away; an untethered device must not
#     depend on a host, so it is opt-in;
#   - the monitor (always on, needs no host; it grew out of the battery guard): every
#     MON_PERIOD s it reads the battery, the thermal zones, the fan, the charger's
#     keepalive status and the kernel-log fault counters (reads only). Its only actions
#     are "stop the client" (oqvr-client, SIGTERM, never SIGKILL) and the return to Android
#     (warm_return). Each rule and its reason is in the monitor block below and in
#     docs/initramfs.md; a rule that only logs never stops anything;
#   - logs for remote debugging: boot-stage lines (`stage NAME STATUS`), the monitor's
#     samples and the kernel log in RAM under /tmp (bounded), and a copy of the stage
#     lines and every MON_PMSG_EVERY-th sample in /dev/pmsg0 (the pstore pmsg zone,
#     kept across the warm return and readable from Android afterwards);
#   - two modes: with oqvr_boot_deadman= on the cmdline a host drives the boot (the init brings up USB and the
#     shell and waits); without it the headset runs on its own, and once the USB shell is up the init starts
#     oqvr-bringup (if the initramfs carries its plan, /etc/oqvr/bringup.plan) in the background: the modules,
#     the read-only root image, Wi-Fi and SSH (oqvr-bringup's header has the stages and their checks);
#   - the USB shell is open unless oqvr_boot_console= is on the command line: then it asks for root's password (the
#     image's root is locked; oqvr-bringup installs the hash the user set);
#   - the user's USB shell switch, off by default: on a boot that runs on its own and carries the user's settings
#     (/etc/oqvr/user, which every launch from the launcher app brings) the telnet shell on the USB link starts only
#     if /etc/oqvr/user/usb_shell reads `on` (the app's setting); `off`, any other value or no file: no shell (the
#     gadget and its address stay, nothing listens). Fail closed: when the userdata handoff's manifest says the launch
#     carried the user's settings (`user_bundle`, an app launch) but /etc/oqvr/user is missing or the kernel logged
#     that the initramfs did not unpack, there is no shell either. A boot without the user's settings that never
#     expected them (not started by the app) and a host-driven boot always have the shell as above. The way back to
#     Android (the power key, the return request, the monitor, the watchdog) and the logs (pstore) never depend on it;
#   - the power key's soft sleep (oqvr-sleepkey: oqvr-sleepd and its hook oqvr-sleep, in this archive): started by the
#     init only when the headset runs on its own and the command line has oqvr_sleep_mode= with `on` (off by default;
#     the words: below); a host-driven boot leaves it to the host;
#   - kernel log follower is inline, survives /dev/kmsg EPIPE and drops duplicates;
#   - diagnostics: front-LED stages (led_stage/led_worker below), the LED and UDC lists
#     and, at the no-UDC timeout, the deferred-probe list on kmsg. BusyBox applet links
#     come from the initramfs (build.py), minus reboot/dd/... (STRIPPED);
#   - LED diagnostic code: on the no-UDC path a background player blinks a code
#     (device/driver flags, the deferred-probe list, uptime, USB controller state) for
#     LEDCODE_CYCLES cycles, then (host mode) force_reset follows; the reset is delayed by at most
#     LEDCODE_MAX s and never later than 60 s before the dead-man deadline (if one is
#     set). With no qcom_wdt it repeats until a long press. A UDC the host never
#     configures plays no code (see above). The dead-man path is unchanged (no code,
#     immediate). The player logs one `usbdiag:` line; the dwc3 debugfs regdump (the only
#     dwc3 debugfs file read) is read at most once per boot, by the player only, with a
#     LC_RD_WAIT s limit;
#   - return-to-Android request: each dead-man pass (the loop runs whether or not the
#     dead-man is on) first checks for /tmp/oqvr/boot-return (created by the power key's
#     return hold, the menu, the bring-up's storage check, the lobby's fault rule, `oqvr-ssh
#     return` or `tools/dev return-android`; its first line, if any, says who asked and why
#     and goes into the return's reason) and, if present, calls
#     warm_return: a OQVR-BOOT-WARM-MARKER line, sync, the read-write volume's close (at most
#     VOL_WAIT s, only on a boot that has it), and if /proc/oqvr_boot_warm_reset reads `armed`
#     a write of `r` there (kernel: PON WARM + PS_HOLD drop, WDT bite backstop); missing or
#     anything else: straight to force_reset. If the device is still up WARM_WAIT s later
#     (plus VOL_WAIT with the volume), the same force_reset (watchdog bite). At most one pass (5 s sleep + pass time) after
#     the request.
#
# Test mode: a test harness may run this script as an ordinary process with every path under OQVR_TEST_ROOT.
# Test mode is impossible as PID 1.
UDC_WAIT=60
USB_CFG_WAIT=120
# oqvr_boot_deadman=: absent = off; present but malformed = DEADMAN_DEFAULT; clamped to MIN..MAX.
DEADMAN_DEFAULT=600
DEADMAN_MIN=120
DEADMAN_MAX=3600
# The monitor (the rules and the reason for each: the monitor block below). Battery temperatures in 0.1 C
# (power_supply units), zone temperatures in milli-C (thermal units). The battery levels are stock Quest OS's own
# (its thermal service's light/severe/shutdown levels for the battery) applied to the pack's fuel gauge, which
# reads about 1.5 C above the pack thermistor stock uses: about 1.5 C of extra margin.
MON_PERIOD=10
BAT_WARN_TEMP=530
BAT_STOP_TEMP=580
BAT_RET_TEMP=590
BAT_WARN_CAP=30
BAT_RET_CAP=25
BAT_READS=3
# Zone levels: CPU, GPU and the other on-die sensors (die: the SoC's tsens zones, which stock throttles from 95-100 C)
# log at ZONE_STOP_CPU and act at ZONE_HARD_CPU; any other zone (board: a PMIC or board thermistor) at the OTHER pair.
ZONE_HARD_CPU=90000
ZONE_HARD_OTHER=75000
ZONE_STOP_CPU=85000
ZONE_STOP_OTHER=70000
ZONE_READS=2
ZONE_SETTLE=30
ZONE_RISE=1000
ZONE_BLIND=60
GAUGE_BLIND=300
# The charger driver's own guard: charging only at 10.0-52.0 C (stock's charger stops above its hard-hot 52 C).
CHG_TEMP_MIN=100
CHG_TEMP_MAX=520
CHG_VMAX=4400000
CHG_READS=2
FAN_READS=2
# Seconds a return waits for the client to end after the stop request (it never waits longer).
MON_STOP_WAIT=10
# Host mode: the hold of the Oops and hard-zone rules lasts only while the host's last heartbeat (as the dead-man
# accepted it, /tmp/oqvr/boot-deadline) is at most MON_HB_FRESH s old: three beats of the host's 60 s heartbeat loop.
# Without a fresh heartbeat nobody on the host is watching, so those rules return as on the headset's own.
MON_HB_FRESH=180
# Every MON_PMSG_EVERY-th sample goes to pmsg (30 s); a return writes the last MON_KEEP samples first.
MON_PMSG_EVERY=3
MON_KEEP=12
# RAM log bounds (bytes): the kernel log and the monitor log each keep one older file beside the current one.
KLOG_MAX=4194304
MONLOG_MAX=262144
WDT_DEVICE=17c10000.watchdog
# LED code. LEDCODE_MAX >= 3 x the longest possible cycle (158.60 s, `tools/led_code.py worst`) + 5 %
# write overhead + setup (regdump read <= LC_RD_WAIT).
LEDCODE_CYCLES=3
LEDCODE_MAX=510
LEDCODE_BRIGHT=255
LEDCODE_STUCK_GAP=20
LC_RD_WAIT=5
# Seconds the warm-reset trigger gets before the watchdog fallback.
WARM_WAIT=10
# Seconds a return waits for the read-write volume's close (only on a boot that has the volume read-write).
VOL_WAIT=10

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
if [ -z "$R" ]; then
	# Applet links are in the initramfs (build.py); no `busybox --install` (it would
	# bring back the stripped applets).
	mount -t proc proc /proc
	mount -t sysfs sysfs /sys
	mount -t devtmpfs devtmpfs /dev
	mkdir -p /dev/pts /config /tmp
	mount -t devpts devpts /dev/pts
	mount -t configfs configfs /config
	mount -t tmpfs tmpfs /tmp
fi
exec >"$LOG_OUT" 2>&1

log() { echo "oqvr-init: [${UP:-?}s] $*"; }
# logk: a log line at the kernel's error level, for the return and reset lines the host checks in the pstore console
# after the return. A running client lowers the console level for its run (`dmesg -n 4`: only errors and worse are
# drawn); a line written at the default level is then still in the kernel log but never reaches a console, so not
# console-ramoops either. A test run (LOG_OUT a file) gets the plain line.
logk() {
	if [ "$LOG_OUT" = /dev/kmsg ]; then echo "<3>oqvr-init: [${UP:-?}s] $*"; else log "$*"; fi
}
# Downstream-kernel hook only. Never present on mainline; guarded so it is a no-op.
bootdone() { [ -w "$R/proc/qkx_bootdone" ] && echo "$1" > "$R/proc/qkx_bootdone"; }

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

hold_forever() { while :; do sleep 3600; done; }

# Print the device node of the qcom_wdt instance at $WDT_DEVICE, if registered.
find_wdt() {
	for w in "$R"/sys/class/watchdog/watchdog*; do
		[ -e "$w/device" ] || continue
		case $(readlink -f "$w/device") in
		*/"$WDT_DEVICE") ;;
		*) continue ;;
		esac
		d=$R/dev/${w##*/}
		if [ -c "$d" ] || { [ -n "$R" ] && [ -f "$d" ]; }; then
			echo "$d"
			return 0
		fi
	done
	return 1
}

# The hardware watchdog: the petter. The loader hands over a running APSS WDT (watchdog_recovery=1) that the
# kernel pets only until watchdog.open_timeout= (90 s) expires. The petter, its own process started as the
# init's first act, opens the device once and keeps it open for the whole boot, writing one byte that is not
# 'V' every PET_EVERY s (a third of the 30 s timeout). It never writes 'V', so neither it nor its death can stop
# the watchdog: a petter that is killed or dies closes the device without the magic character, which leaves the
# watchdog running with nobody petting it (bark at 29 s: panic, then the warm reset; else the bite at 30 s).
# It stops petting (and keeps the device open, unwritten) when:
#   - a reset path is armed (/tmp/oqvr/boot-reset, force_reset): the watchdog then takes the device back to Android;
#   - the monitor has not finished a pass for PET_MON_STALE s (/tmp/oqvr/boot-mon-alive): a hung monitor means nothing
#     on the headset is watching the battery and the heat any more, so the device returns to Android.
# What it catches: any hang that keeps the petter or the monitor from running (a stuck kernel, scheduler or
# init) ends in Android without the long press. The warm return does not depend on it: the kernel's warm-reset
# trigger re-arms the watchdog itself with its own short timeout. State for reads: /tmp/oqvr/boot-wdt.
PET_EVERY=10
PET_MON_STALE=60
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
	log "watchdog $1 held open by the petter: a pet every ${PET_EVERY}s while the monitor runs (never 'V')"
	while :; do
		uptime_s
		if [ -e "$R/tmp/oqvr/boot-reset" ]; then
			log "watchdog: a reset is armed; petting stopped at pet $wp_n (last at uptime ${wp_last:-none}s); the device stays open, unwritten"
			echo "state=stopped why=reset-armed dev=$1 pets=$wp_n last=${wp_last:-none} up=$UP" 2>/dev/null > "$R/tmp/oqvr/boot-wdt"
			hold_forever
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
			hold_forever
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
		sleep 1
	done
}

# First act: the petter takes the watchdog over from the kernel.
uptime_s
if wdt_dev=$(find_wdt); then
	wdt_petter "$wdt_dev" &
	echo $! > "$R/tmp/oqvr/boot-wdt.pid"
	log "watchdog $wdt_dev: petter started (pid $!)"
else
	log "no qcom_wdt device for $WDT_DEVICE at init start; nothing to take over or pet"
fi

# Force a reset through the hardware watchdog. Does not return. Only one caller arms it (mkdir is the lock);
# later callers just hold. The lock directory /tmp/oqvr/boot-reset is also the petter's stop sign: if the petter is
# alive it holds the device, stops petting within a second and never writes 'V', so the watchdog bites as
# below (the device cannot be opened twice). Without a live petter (none started, or it died: its close left
# the watchdog running) the caller's shell opens the device on fd 3 itself and keeps it for good, never written.
force_reset() {
	uptime_s
	mkdir -p "$R/tmp/oqvr" 2>/dev/null
	if ! mkdir "$R/tmp/oqvr/boot-reset" 2>/dev/null; then
		log "reset requested ($1) but already armed: $(cat "$R/tmp/oqvr/boot-reset/reason" 2>/dev/null)"
		hold_forever
	fi
	echo "$1 (uptime ${UP}s)" > "$R/tmp/oqvr/boot-reset/reason"
	# LED: red fast blink. Only a /tmp write here; led_worker applies it within ~1 s.
	echo reset 2>/dev/null > "$R/tmp/oqvr/boot-reset/led"
	logk "RESET: $1"
	pmsg_put "reset: $1"
	bootdone r
	# The read-write volume's close, in the background: the reset below does not wait for it (the bite comes ~30 s
	# after the last pet, time the close mostly gets); a no-op without the volume or once a return started it.
	if volume_rw; then
		volume_close < /dev/null &
	fi
	dev=$(find_wdt)
	if [ -z "$dev" ]; then
		echo stuck 2>/dev/null > "$R/tmp/oqvr/boot-reset/led"
		log "RESET FAILED: no qcom_wdt device for $WDT_DEVICE; cannot self-reset; needs a long power-button press"
		# Nothing left to delay: show the LED code (path 4) until the long press,
		# alternating with the slow red blink. Waits for an earlier player to stop.
		lc_old=
		read -r lc_old 2>/dev/null < "$R/tmp/oqvr/led-code.pid"
		echo starting 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
		ledcode_player 4 0 "$lc_old" &
		echo $! 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
		hold_forever
	fi
	# A live petter (its pid answers; the init's shell reaps a dead one) that opened the node holds it. A dead one
	# closed it without 'V' (the watchdog runs on, unpetted): open it here instead.
	fr_pet=
	fr_st=
	read -r fr_pet 2>/dev/null < "$R/tmp/oqvr/boot-wdt.pid"
	read -r fr_st _ 2>/dev/null < "$R/tmp/oqvr/boot-wdt"
	if [ -n "$fr_pet" ] && kill -0 "$fr_pet" 2>/dev/null && { [ "$fr_st" = state=petting ] || [ "$fr_st" = state=stopped ]; }; then
		echo "$dev" > "$R/tmp/oqvr/boot-reset/device"
		log "watchdog $dev held open and never written: expect the bite ~30 s after the petter's last pet (cold; the petter, pid $fr_pet, stops petting now and never writes 'V'); with quest2_warm_reset.oqvr_boot_on_panic=1 the bark ~29 s panics instead and panic=10 ends warm ~10 s later (<= ~41 s after uptime ${UP}s)"
		hold_forever
	fi
	if command exec 3>"$dev"; then
		echo "$dev" > "$R/tmp/oqvr/boot-reset/device"
		log "watchdog $dev held open and never written: expect the bite ~30 s after uptime ${UP}s (cold); with quest2_warm_reset.oqvr_boot_on_panic=1 the bark ~29 s panics instead and panic=10 ends warm ~41 s after (<= ~61 s)"
		hold_forever
	fi
	# Open failed although qcom_wdt is registered (something else holds it).
	# Fallback: crash; with panic=0 the kernel stops and stops pinging (bite);
	# with panic=N it restarts N s later, warm if quest2_warm_reset.oqvr_boot_on_panic=1.
	log "watchdog $dev open failed; fallback: sysrq crash (panic=0: then bite; panic=N: restart N s later, warm with quest2_warm_reset.oqvr_boot_on_panic=1)"
	echo c > "$R/proc/sysrq-trigger"
	hold_forever
}

# The power-key sleep (oqvr-sleep, outside this archive) keeps the mark /tmp/oqvr/sleep/asleep while it has the
# display blanked and the CPUs' deep idle allowed. A monitor action or a return asks its guard to light the
# display and put the idle setting back: /tmp/oqvr/sleep-wake holds the reason (this writes /tmp only). $1 = the
# reason, $2 = seconds to wait for the mark to go (0 = none); never longer, whatever the guard does.
sleep_wake() {
	[ -e "$R/tmp/oqvr/sleep/asleep" ] || return 0
	echo "$1" 2>/dev/null > "$R/tmp/oqvr/sleep-wake"
	log "sleep: wake requested ($1)"
	sw=0
	while [ "$sw" -lt "$2" ] && [ -e "$R/tmp/oqvr/sleep/asleep" ]; do
		sleep 1
		sw=$((sw + 1))
	done
	[ "$2" -gt 0 ] && [ -e "$R/tmp/oqvr/sleep/asleep" ] && log "sleep: still marked asleep after ${2}s; going on"
	return 0
}

# The app's read-write volume, before a return: only when the handoff made it read-write this boot.
volume_rw() { grep -q '^volume read-write ' "$R/sys/kernel/quest2_handoff/status" 2>/dev/null; }

# One close of the volume: its lines to the log, its result as one pmsg record for the app (`volume: closed` or
# `volume: close failed: WHY`). The image's oqvr-rwvol (static) unmounts it wherever it is mounted (a mount it cannot
# unmount is remounted read-only, which writes the journal back and marks the filesystem clean), flushes the device's
# cache (SYNCHRONIZE CACHE) and removes the handoff's volume devices, users first: qkx-vol (linear), qkx-volc
# (crypt), qkx-volt (linear over the partition). Without the image nothing of ours mounted it: a plain unmount of
# whatever is mounted from the volume's device, by its mount point from /proc/mounts.
volume_close_run() {
	if [ -x "$R/stage2/usr/local/sbin/oqvr-rwvol" ]; then
		"$R/stage2/usr/local/sbin/oqvr-rwvol" close 2>&1 | {
			vs=
			while read -r vl; do
				log "volume: $vl"
				case $vl in
				"OQVR_RWVOL stop "*) vs=${vl#OQVR_RWVOL stop } ;;
				"OQVR_RWVOL_END 0") pmsg_put "volume: closed" ;;
				OQVR_RWVOL_END*) pmsg_put "volume: close failed: ${vs:-exit ${vl#OQVR_RWVOL_END }}" ;;
				esac
			done
		}
		return 0
	fi
	log "volume: no oqvr-rwvol in the image; unmounting its mounts only"
	vf=
	for vm in $(awk '$1 == "/dev/mapper/qkx-vol" { print $2 }' "$R/proc/mounts" 2>/dev/null | sed '1!G;h;$!d'); do
		umount "$vm" 2>/dev/null || { log "volume: umount $vm failed"; vf="$vf $vm"; }
	done
	if [ -n "$vf" ]; then
		pmsg_put "volume: close failed: still mounted on$vf"
	else
		pmsg_put "volume: closed"
	fi
}

# Close the volume before a return: once per boot (the first caller; a later one returns at once), and for at most
# VOL_WAIT s. Past that the return goes on and says so in the log and pmsg (`volume: not closed within N s`). That is
# safe: the close keeps running until the reset, ext4's journal (ordered data, barriers) replays at the next open as
# after a power loss, and every write still lands only in the volume's own blocks (the storage driver's allowlist);
# what is lost is data not yet written back. Count-based 1 s steps: the one child that can cut a step short (SIGCHLD)
# is the close itself, and then its mark is there.
volume_close() {
	volume_rw || return 0
	mkdir -p "$R/tmp/oqvr" 2>/dev/null
	mkdir "$R/tmp/oqvr/volume-close" 2>/dev/null || return 0
	(volume_close_run; : > "$R/tmp/oqvr/volume-close/done") < /dev/null &
	vc=0
	while [ "$vc" -lt "$VOL_WAIT" ] && [ ! -e "$R/tmp/oqvr/volume-close/done" ]; do
		sleep 1
		vc=$((vc + 1))
	done
	[ -e "$R/tmp/oqvr/volume-close/done" ] && return 0
	uptime_s
	log "volume: not closed within ${VOL_WAIT}s; returning without it (ext4's journal replays at the next open)"
	pmsg_put "volume: not closed within ${VOL_WAIT} s"
}

# Return to Android. Does not return. Callers: the dead-man loop (for /tmp/oqvr/boot-return) and the
# monitor, each in its own process. If another reset path is already armed: force_reset (it logs and holds).
# Only the first caller goes on (mkdir lock); a later one logs and holds, since the first one's own
# WARM_WAIT fallback to force_reset still covers the reset. The kernel trigger /proc/oqvr_boot_warm_reset
# (quest2-warm-reset driver) reads `armed` or `refused`; missing, unreadable or not `armed`: log why and
# force_reset at once. Armed: one OQVR-BOOT-WARM-MARKER <boot_id> <uptime> line to /dev/kmsg at the error level (logk,
# so it lands in console-ramoops whatever console level a client set), then a background child syncs, closes the
# read-write volume (volume_close, at most VOL_WAIT s) and writes `r` to the trigger: PON warm reset + PS_HOLD
# drop, with the driver's short APSS WDT bite as backstop. No reboot(2) and no device_shutdown, so the
# fan keeps its duty until the reset. The child keeps a hung sync from holding this shell; if the write
# fails or returns, the device is still up WARM_WAIT s later (WARM_WAIT + VOL_WAIT on a boot with the volume
# read-write) and force_reset runs (once the kernel has stopped the other CPUs only the driver's backstop is left).
# /tmp/oqvr/boot-warm (reason and uptime) is for tools/dev's poll and never read here.
warm_return() {
	uptime_s
	if [ -e "$R/tmp/oqvr/boot-reset" ]; then
		log "warm reset skipped: another reset path is already armed"
		force_reset "$1"
	fi
	mkdir -p "$R/tmp/oqvr" 2>/dev/null
	if ! mkdir "$R/tmp/oqvr/boot-warm.lock" 2>/dev/null; then
		log "warm reset requested ($1) but one is already in progress: $(cat "$R/tmp/oqvr/boot-warm" 2>/dev/null)"
		hold_forever
	fi
	sleep_wake "return: $1" 3
	wr=
	read -r wr 2>/dev/null < "$R/proc/oqvr_boot_warm_reset"
	if [ "$wr" != armed ]; then
		if [ -e "$R/proc/oqvr_boot_warm_reset" ]; then
			log "warm reset: /proc/oqvr_boot_warm_reset says '$wr' (not armed); watchdog reset instead"
		else
			log "warm reset: no /proc/oqvr_boot_warm_reset (kernel without quest2-warm-reset); watchdog reset instead"
		fi
		force_reset "$1"
	fi
	bid=
	read -r bid 2>/dev/null < "$R/proc/sys/kernel/random/boot_id"
	upf=
	read -r upf _ 2>/dev/null < "$R/proc/uptime"
	echo "$1 (uptime ${UP}s)" 2>/dev/null > "$R/tmp/oqvr/boot-warm"
	led_stage reset
	pmsg_put "return: $1"
	logk "OQVR-BOOT-WARM-MARKER ${bid:-no-boot-id} ${upf:-no-uptime}"
	ww=$WARM_WAIT
	volume_rw && ww=$((WARM_WAIT + VOL_WAIT))
	logk "warm reset: sync, then r to /proc/oqvr_boot_warm_reset (PON WARM + PS_HOLD); watchdog fallback in ${ww}s"
	(sync; volume_close; printf r > "$R/proc/oqvr_boot_warm_reset") < /dev/null &
	# Wait ww s of uptime in 1 s steps: a single `sleep 10` returns early when the
	# child exits (SIGCHLD interrupts BusyBox's in-shell sleep). At most 2 x ww
	# steps, so a stuck uptime cannot stretch it; an unreadable one ends it at once.
	w0=$UP
	n=0
	while [ "$n" -lt $((2 * ww)) ]; do
		sleep 1
		n=$((n + 1))
		uptime_s
		[ "$UP" -ge $((w0 + ww)) ] && break
	done
	log "warm reset did not happen within ${ww}s; falling back to the watchdog"
	force_reset "$1"
}

# --- Front status LED ------------------------------------------------------
# Shows state to someone watching the headset when there is no USB link:
#   red solid         init running, waiting for a UDC
#   green solid       gadget bound to a UDC, waiting for the host to configure it
#   green heartbeat   host configured the gadget: telnet ready
#   white solid       telnetd and an SSH server (dropbear or sshd) both run: ready, with or without the cable
#   red fast blink    a reset path is armed (100/100 ms); the watchdog bites ~30 s later
#   green fast blink  the power key is held inside its return window: releasing it now returns to Android
#                     (/tmp/oqvr/led-cue, written by oqvr-sleepd; the same LED attributes as every other stage)
#   blue slow blink   asleep (the power key's soft sleep; red and green off; 0.5 s every 3 s): only when the sleep
#                     hook asks for it (/tmp/oqvr/led-sleep reads `asleep`; oqvr-sleep writes it unless OQVR_SLEEP_LED=0);
#                     the reset and the return cue win over it, it wins over white
#   red slow blink    reset wanted but no qcom_wdt (1000/1000 ms): needs a long press
#   blue heartbeat    kernel default trigger (DT): kernel alive. Touched only for white (blue solid);
#                     leaving white puts back the trigger blue had before
# Callers only write the wanted stage to /tmp (led_stage, force_reset); led_worker, a separate process, applies it, so a
# failing or stuck LED write can never delay init or a reset path. Once a reset is armed, /tmp/oqvr/boot-reset/led wins over
# everything; otherwise white wins over /tmp/oqvr/led-state while both servers run, and the sleep colour over white. The worker
# looks for them in the process list itself every pass (svc_up) rather than being told, so white also ends by itself
# when either one stops, however it was stopped. Writes are best-effort and only touch brightness, trigger, delay_on,
# delay_off and multi_intensity of /sys/class/leds/<name> for LEDs with a red or green colour field (e.g. red:status),
# plus blue for white, or, if there are none, of the first multicolour LED. Flash LEDs are skipped. The worker re-scans
# every second, so a late-probing LED still gets the current stage.
led_stage() { echo "$1" 2>/dev/null > "$R/tmp/oqvr/led-state"; }

# 0 if a live (not zombie or dead) telnetd and SSH server (dropbear or sshd) are in the process list. Reads
# /proc/<pid>/stat only ("pid (comm) state ...").
svc_up() {
	sv_t=
	sv_s=
	# The user turned the USB shell off: an SSH server alone is the ready state.
	[ -e "$R/tmp/oqvr/usb-shell-off" ] && sv_t=1
	for sv_p in "$R"/proc/[0-9]*/stat; do
		sv_l=
		read -r sv_l 2>/dev/null < "$sv_p" || continue
		case $sv_l in
		*" (telnetd) "[!ZX]*) sv_t=1 ;;
		*" (dropbear) "[!ZX]*|*" (sshd) "[!ZX]*) sv_s=1 ;;
		*) continue ;;
		esac
		[ -n "$sv_t" ] && [ -n "$sv_s" ] && return 0
	done
	return 1
}

led_w() { echo "$2" 2>/dev/null > "$1" || LED_ERR=1; }

# LED_MAX = max_brightness of LED dir $1 (255 if unreadable).
led_max() {
	m=
	read -r m _ 2>/dev/null < "$1/max_brightness"
	if to_num "$m" && [ "$NUM" -gt 0 ]; then LED_MAX=$NUM; else LED_MAX=255; fi
}

# led_mode DIR off|solid|heartbeat|blink [ON_MS OFF_MS]
led_mode() {
	led_max "$1"
	case $2 in
	off) led_w "$1/trigger" none; led_w "$1/brightness" 0 ;;
	solid) led_w "$1/trigger" none; led_w "$1/brightness" "$LED_MAX" ;;
	heartbeat) led_w "$1/brightness" "$LED_MAX"; led_w "$1/trigger" heartbeat ;;
	blink)
		led_w "$1/brightness" "$LED_MAX"
		led_w "$1/trigger" timer
		led_w "$1/delay_on" "$3"
		led_w "$1/delay_off" "$4"
		;;
	esac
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

led_apply() {
	case $1 in
	red) col=red; mode=solid ;;
	green) col=green; mode=solid ;;
	green-hb) col=green; mode=heartbeat ;;
	reset) col=red; mode="blink 100 100" ;;
	cue) col=green; mode="blink 100 100" ;;
	sleep) col=blue; mode="blink 500 2500" ;;
	stuck) col=red; mode="blink 1000 1000" ;;
	white) col=white; mode=solid ;;
	*) log "led: unknown stage '$1'"; return ;;
	esac
	LED_ERR=
	did=
	if [ -n "$LED_MC" ]; then
		led_max "$LED_MC"
		v=
		for c in $LED_MC_IDX; do
			case $col:$c in
			red:red|green:green|blue:blue|white:red|white:green|white:blue) v="$v $LED_MAX" ;;
			*) v="$v 0" ;;
			esac
		done
		led_w "$LED_MC/multi_intensity" "${v# }"
		led_mode "$LED_MC" $mode
		did="${LED_MC##*/}=$col ${mode%% *}"
	elif [ "$col" = white ]; then
		for d in $LED_RED $LED_GREEN; do
			led_mode "$d" solid
			did="$did ${d##*/}=solid"
		done
		if [ -n "$LED_BLUE" ]; then
			blue_hold
			led_mode "$LED_BLUE" solid
			did="$did ${LED_BLUE##*/}=solid"
		fi
	elif [ "$col" = blue ]; then
		# Asleep: red and green off, blue alone (its own trigger kept for the way back, as for white).
		for d in $LED_RED $LED_GREEN; do
			led_mode "$d" off
			did="$did ${d##*/}=off"
		done
		if [ -n "$LED_BLUE" ]; then
			blue_hold
			led_mode "$LED_BLUE" $mode
			did="$did ${LED_BLUE##*/}=${mode%% *}"
		fi
	else
		on=$LED_RED
		off=$LED_GREEN
		if [ "$col" = green ]; then on=$LED_GREEN; off=$LED_RED; fi
		if [ -n "$off" ]; then led_mode "$off" off; did="${off##*/}=off"; fi
		if [ -n "$on" ]; then led_mode "$on" $mode; did="$did ${on##*/}=${mode%% *}"; fi
		blue_back
		[ -n "$BLUE_BACK" ] && did="$did $BLUE_BACK"
	fi
	did=${did# }
	log "led: stage $1: ${did:-no status LED}${LED_ERR:+ (some LED writes failed)}"
}

# Before white or the sleep colour: keep blue's own trigger (the kernel's heartbeat) once, for the way back; the
# LED code player reads the same file.
blue_hold() {
	if [ -z "$BLUE_TRIG" ]; then
		t=
		read -r t 2>/dev/null < "$LED_BLUE/trigger"
		case $t in
		*"["*"]"*) t=${t#*\[}; BLUE_TRIG=${t%%\]*} ;;
		*) BLUE_TRIG=none ;;
		esac
		echo "$BLUE_TRIG" 2>/dev/null > "$R/tmp/oqvr/led-blue"
	fi
	BLUE_HELD=1
}

# After white or the sleep colour: blue gets its own trigger back (or goes dark if it had none). BLUE_BACK: what was
# done.
blue_back() {
	BLUE_BACK=
	[ -n "$BLUE_HELD" ] && [ -n "$LED_BLUE" ] || return 0
	if [ -n "$BLUE_TRIG" ] && [ "$BLUE_TRIG" != none ]; then
		led_w "$LED_BLUE/trigger" "$BLUE_TRIG"
	else
		led_mode "$LED_BLUE" off
	fi
	BLUE_HELD=
	BLUE_BACK="${LED_BLUE##*/}=${BLUE_TRIG:-none}"
}

led_worker() {
	trap '' HUP INT TERM
	BLUE_TRIG=
	BLUE_HELD=
	names=-
	applied=
	paused=
	while :; do
		uptime_s
		# Pause while the LED code player runs: its PID is in /tmp/oqvr/led-code.pid
		# and it is alive. Afterwards re-apply the current stage to every LED.
		lcp=
		read -r lcp 2>/dev/null < "$R/tmp/oqvr/led-code.pid"
		case $lcp in
		[1-9]*)
			if kill -0 "$lcp" 2>/dev/null; then
				[ -n "$paused" ] || log "led: paused for the LED code (pid $lcp)"
				paused=1
				applied=
				sleep 1
				continue
			fi
			;;
		esac
		[ -z "$paused" ] || log "led: LED code ended, stages resumed"
		paused=
		st=
		read -r st 2>/dev/null < "$R/tmp/oqvr/boot-reset/led"
		if [ -z "$st" ]; then
			read -r st 2>/dev/null < "$R/tmp/oqvr/led-state"
			svc_up && st=white
			# The power key's sleep (oqvr-sleep, unless OQVR_SLEEP_LED=0): the sleep colour while asleep.
			slp=
			read -r slp 2>/dev/null < "$R/tmp/oqvr/led-sleep"
			[ "$slp" = asleep ] && st=sleep
			# The power key's return cue (oqvr-sleepd): shown while the key is held inside the return window.
			cue=
			read -r cue 2>/dev/null < "$R/tmp/oqvr/led-cue"
			[ "$cue" = return ] && st=cue
		fi
		led_scan
		if [ "$LED_NAMES" != "$names" ]; then
			names=$LED_NAMES
			log "leds:${LED_NAMES:- none} (red=${LED_RED##*/} green=${LED_GREEN##*/} multicolor=${LED_MC##*/})"
			applied=
		fi
		if [ -n "$st" ] && [ "$st" != "$applied" ]; then
			led_apply "$st"
			applied=$st
		fi
		sleep 1
	done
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
27 9ba40000.ramoops /reserved-memory/ramoops@9ba40000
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
# (path 4) reuses the result. UD_STATE: ok | missing | timeout | error (| busy: another player is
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

# lc_cycle STOP: play LC_TL once. STOP=1: return 1 at the next symbol once a reset is
# armed (/tmp/oqvr/boot-reset), so the reset path gets the LEDs back within one symbol.
lc_cycle() {
	for lc_s in $LC_TL; do
		if [ "$1" = 1 ] && [ -e "$R/tmp/oqvr/boot-reset" ]; then return 1; fi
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

# ledcode_player PATH CYCLES [WAIT_PID]. CYCLES 0 = forever (path 4: no watchdog), then
# alternating with LEDCODE_STUCK_GAP s of the 'stuck' slow red blink. The caller writes
# "starting" to /tmp/oqvr/led-code.pid before the fork and the new PID right after it.
ledcode_player() {
	if [ -n "$3" ]; then
		lc_i=0
		while kill -0 "$3" 2>/dev/null && [ $lc_i -lt 30 ]; do sleep 0.2; lc_i=$((lc_i + 1)); done
	fi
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
	log "ledcode: cycle $((LC_MS / 1000)).$(((LC_MS % 1000) / 100)) s, cycles ${2} (0 = until a long press)"
	LC_ME=
	lc_i=0
	while [ $lc_i -lt 30 ]; do
		read -r LC_ME 2>/dev/null < "$R/tmp/oqvr/led-code.pid"
		case $LC_ME in [1-9]*) break ;; esac
		LC_ME=
		sleep 0.1
		lc_i=$((lc_i + 1))
	done
	if [ "$2" != 0 ] && [ -e "$R/tmp/oqvr/boot-reset" ]; then
		log "ledcode: reset already armed; not played"
		return
	fi
	lc_led_setup
	case $? in
	1) log "ledcode: no red/green/blue LED; not played"; return ;;
	2) log "ledcode: every LED write failed; not played"; return ;;
	esac
	LC_BLUE_TRIG=${LC_BLUE_TRIG:-none}
	log "ledcode: playing on red=${LED_RED##*/} green=${LED_GREEN##*/} blue=${LED_BLUE##*/} multicolor=${LED_MC##*/} (blue trigger ${LC_BLUE_TRIG})"
	if [ "$2" = 0 ]; then
		while :; do
			lc_handback
			echo idle 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
			sleep "$LEDCODE_STUCK_GAP"
			echo "$LC_ME" 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
			lc_sleep 1000
			lc_led_setup
			lc_cycle 0
		done
	fi
	lc_sleep 1000
	lc_k=0
	while [ $lc_k -lt "$2" ]; do
		if ! lc_cycle 1; then
			lc_handback
			uptime_s
			log "ledcode: reset armed; stopped in cycle $((lc_k + 1)), LEDs handed back"
			return
		fi
		lc_k=$((lc_k + 1))
	done
	lc_handback
	uptime_s
	log "ledcode: $lc_k cycle(s) done, LEDs handed back"
}

# ledcode_then_reset PATH REASON (main shell): play the code in the background, wait
# for it with a hard limit, then force_reset. Never returns. The wait ends when the
# player exits, LEDCODE_MAX s after the start, or 60 s before the dead-man deadline,
# whichever comes first; the dead-man itself is untouched and stays the backstop.
ledcode_then_reset() {
	uptime_s
	lc_t0=$UP
	echo starting 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
	ledcode_player "$1" "$LEDCODE_CYCLES" &
	lc_pid=$!
	echo "$lc_pid" 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
	log "ledcode: player $lc_pid (path $1); reset when it ends, by uptime $((lc_t0 + LEDCODE_MAX))s at the latest"
	lc_n=0
	while kill -0 "$lc_pid" 2>/dev/null; do
		uptime_s
		if [ "$UP" -ge $((lc_t0 + LEDCODE_MAX)) ]; then
			log "ledcode: time limit (${LEDCODE_MAX}s) reached"
			break
		fi
		lc_dl=
		read -r lc_dl _ 2>/dev/null < "$R/tmp/oqvr/boot-deadline"
		if to_num "${lc_dl#deadline_uptime=}" && [ $((UP + 60)) -ge "$NUM" ]; then
			log "ledcode: dead-man deadline ${NUM}s is <= 60 s away; resetting now"
			break
		fi
		# Coarse backstop if uptime stopped advancing: each pass sleeps >= 0.5 s.
		[ $lc_n -ge $((LEDCODE_MAX * 2)) ] && break
		lc_n=$((lc_n + 1))
		sleep 0.5
	done
	force_reset "$2"
}

# Follow the kernel log into /tmp/kernel.log. BusyBox dmesg can't follow and cat exits on EPIPE (reader overrun), so
# restart cat and drop records already written (by sequence number). Dictionary continuation lines (leading space) are
# skipped. Bounded: past KLOG_MAX bytes the file becomes /tmp/kernel.log.1 (the one before is dropped) and a new one
# starts (KLOG_MAX 0: one file, never rotated). It also counts the kernel-log lines the monitor acts on, since boot,
# into /tmp/oqvr/log/klog.count ("oops=N trip=N lcdbf=N geni=N lcdbr=N", replaced whole on every change). The classes and
# their patterns are /etc/klog-patterns (KLOG_PATTERNS), the one set the host tools judge by as well; what each class
# means is there. Without that file (or with a class missing from it) the follower writes no counts: the monitor then
# says its kernel-log rules are blind.
KLOG_PATTERNS=$R/etc/klog-patterns
klog() {
	while :; do cat "$R/dev/kmsg"; sleep 1; done | awk -v out="$R/tmp/kernel.log" -v max="$KLOG_MAX" \
		-v cnt="$LOGDIR/klog.count" -v pf="$KLOG_PATTERNS" -v q="'" '
		function dump() {
			if (!ok) return
			printf "oops=%d trip=%d lcdbf=%d geni=%d lcdbr=%d\n", c["oops"], c["trip"], c["lcdbf"], c["geni"], c["lcdbr"] > (cnt ".new")
			close(cnt ".new")
			system("mv -f " q cnt ".new" q " " q cnt q)
		}
		BEGIN {
			np = 0
			while ((getline l < pf) > 0) {
				if (l ~ /^#/ || l !~ /[^ ]/) continue
				split(l, w, " ")
				p = l
				sub(/^[^ ]+ +[^ ]+ +/, "", p)
				if (p == "" || (w[2] != "cs" && w[2] != "ci")) continue
				np++
				pn[np] = w[1]
				pci[np] = (w[2] == "ci")
				pre[np] = p
				have[w[1]] = 1
			}
			close(pf)
			ok = have["oops"] && have["trip"] && have["lcdbf"] && have["geni"] && have["lcdbr"]
			dump()
		}
		/^ / { next }
		{
			sep = index($0, ";")
			if (!sep) next
			split(substr($0, 1, sep - 1), f, ",")
			if (f[2] !~ /^[0-9]+$/) next
			seq = f[2] + 0
			if (seen && seq <= last) next
			seen = 1
			last = seq
			msg = substr($0, sep + 1)
			line = sprintf("[%12.6f] %s", f[3] / 1000000, msg)
			print line >> out
			fflush(out)
			bytes += length(line) + 1
			if (max > 0 && bytes > max) {
				close(out)
				system("mv -f " q out q " " q out ".1" q)
				bytes = 0
			}
			# Lines of the init itself may name a class in their text (the Oops and hard-zone rules): never
			# counted.
			if (!ok || msg ~ /^oqvr-init: /) next
			lc = tolower(msg)
			hit = 0
			for (i = 1; i <= np; i++)
				if ((pci[i] ? lc : msg) ~ pre[i]) { c[pn[i]]++; hit = 1 }
			if (hit) dump()
		}'
}

# The return request's reason, in RET_WHY: the first line of /tmp/oqvr/boot-return (who asked and why, written by the
# requester: the power key, the menu, the storage check, the lobby), at most RET_WHY_MAX bytes, printable ASCII only.
# An empty file (a PC tool's plain request) gives an empty RET_WHY. It ends up in the return's pmsg record, which the
# app reads after the return and shows.
RET_WHY_MAX=160
return_why() {
	RET_WHY=$(head -c "$RET_WHY_MAX" "$R/tmp/oqvr/boot-return" 2>/dev/null | head -n 1 | tr -d '\r\n' | tr -c ' -~' '?')
}

# Heartbeat dead-man (DEADMAN > 0): reset DEADMAN s after the last heartbeat; before the first one,
# DEADMAN s after boot. `tools/dev heartbeat` writes the target's uptime (seconds, from /proc/uptime)
# into /tmp/oqvr/boot-heartbeat. New content counts only if it is a plain number of seconds, not ahead of the
# current uptime and newer than the last accepted one; anything else (partial, garbled, future, stale)
# is logged once and never accepted later. The deadline never moves earlier; /tmp/oqvr/boot-deadline shows it.
# DEADMAN 0 (no oqvr_boot_deadman= on the cmdline): the loop still runs, for the return request below, and
# still checks heartbeats (so `tools/dev heartbeat` reports the same way), but never resets for a
# missing one; /tmp/oqvr/boot-deadline says deadline_uptime=off.
# Return request: /tmp/oqvr/boot-return, checked at the top of every pass, resets now:
# warm_return (kernel warm-reset trigger, then the same force_reset as a fallback). Nothing
# removes the file; warm_return never returns.
deadman() {
	trap '' HUP INT TERM
	base=0
	hb=
	seen=
	warned=
	n=0
	shown=
	while :; do
		uptime_s
		if [ -e "$R/tmp/oqvr/boot-return" ]; then
			return_why
			logk "return-android: request /tmp/oqvr/boot-return seen${RET_WHY:+ ($RET_WHY)}"
			warm_return "return-android requested${RET_WHY:+: $RET_WHY}"
		fi
		raw=
		read -r raw _ 2>/dev/null < "$R/tmp/oqvr/boot-heartbeat"
		if [ -n "$raw" ] && [ "$raw" != "$seen" ]; then
			seen=$raw
			if [ -n "$UP_OK" ] && to_num "${raw%%.*}" && [ "$NUM" -le "$UP" ] &&
			   [ "$NUM" -gt "$base" ]; then
				base=$NUM
				n=0
				if [ "$DEADMAN" -eq 0 ]; then
					[ -n "$hb" ] || log "dead-man: off; first heartbeat at uptime ${base}s noted (no reset for a missing one)"
				elif [ -z "$hb" ]; then
					log "dead-man: first heartbeat at uptime ${base}s; reset at uptime $((base + DEADMAN))s unless refreshed"
				elif [ -n "$warned" ]; then
					log "dead-man: heartbeat at uptime ${base}s; reset postponed to uptime $((base + DEADMAN))s"
				fi
				hb=$base
				warned=
			else
				log "dead-man: ignored heartbeat '$raw' (uptime ${UP}s, last accepted ${hb:-none})"
			fi
		fi
		if [ "$DEADMAN" -eq 0 ]; then
			if [ "$shown" != "off-$hb" ]; then
				echo "deadline_uptime=off heartbeat=${hb:-none}" > "$R/tmp/oqvr/boot-deadline"
				shown=off-$hb
			fi
		else
			deadline=$((base + DEADMAN))
			if [ "$shown" != "$deadline" ]; then
				echo "deadline_uptime=$deadline heartbeat=${hb:-none}" > "$R/tmp/oqvr/boot-deadline"
				shown=$deadline
			fi
			[ "$UP" -ge "$deadline" ] && break
			# Coarse backstop if uptime stopped advancing: each pass sleeps >= 5 s, and n
			# restarts only at an accepted heartbeat, so this never fires early.
			[ $((n * 5)) -ge "$DEADMAN" ] && break
			if [ -z "$warned" ] && [ $((UP + 60)) -ge "$deadline" ]; then
				log "dead-man: watchdog reset in <= 60 s (no heartbeat since uptime ${hb:-0}s)"
				warned=1
			fi
			n=$((n + 1))
		fi
		sleep 5
	done
	force_reset "dead-man: no heartbeat for ${DEADMAN}s (last ${hb:-none}, oqvr_boot_deadman=$DEADMAN)"
}

# --- The monitor ----------------------------------------------------------------------------------------
# One process, reads only, every MON_PERIOD s. It grew out of the battery guard: a headset running on its own has
# no host watching it, so the few checks that protect the hardware, or keep the way back to Android open, run
# here. Each rule below says why it exists; a rule that only logs never stops anything. The actions:
#   stop the client  `oqvr-client stop REASON`: one SIGTERM to the streaming client, never SIGKILL; the client is
#                    not started again until the user asks (a press of the power key, or oqvr-client start).
#   return           the warm return to Android (warm_return), after the client stop and at most MON_STOP_WAIT s
#                    of waiting for it, with the reason and the last MON_KEEP samples in pmsg and the kernel log.
#   hold             host mode only (MON_HOLD=1: oqvr_boot_deadman= on the command line), for the Oops rule and the
#                    hard-zone rule: stop the client and log, no return. The developer's PC is watching this boot,
#                    keeps reading the headset and returns it itself. Only while the host's heartbeat is fresh
#                    (MON_HB_FRESH): once it is older, or there has been none, the rule returns as on its own.
#                    Every other return rule acts in both modes.
# Reads, the log files and the shells stay available whatever a rule did; nothing here waits for a key press.
# Its own process, so a sysfs read that hangs can never hold up the return request or the dead-man.
#
# The block between the BEGIN/END markers reads sensors and judges them; it needs R, UP, log, to_num and the
# action hooks mon_client_alive, mon_act_stop and mon_act_return, and is tested on its own.
# BEGIN monitor
# GV = the integer in the first word of file $1 (a leading - allowed); return 1 (GV empty) if the
# file is unreadable or the value is not 1..6 digits.
guard_val() {
	GV=
	gv=
	read -r gv _ 2>/dev/null < "$1"
	gs=
	case $gv in -*) gs=-; gv=${gv#-} ;; esac
	to_num "$gv" || return 1
	GV=$gs$NUM
}

# MI = the integer in $1 (a leading - allowed, up to 9 digits); return 1 (MI empty) otherwise.
mon_int() {
	MI=$1
	mi_s=
	case $MI in -*) mi_s=-; MI=${MI#-} ;; esac
	case $MI in ''|*[!0-9]*) MI=; return 1 ;; esac
	while :; do case $MI in 0?*) MI=${MI#0} ;; *) break ;; esac; done
	[ ${#MI} -le 9 ] || { MI=; return 1; }
	MI=$mi_s$MI
}

# GUARD_PS = the battery's power_supply dir: `battery` if it has a capacity file, else the first
# supply whose type reads Battery (a fuel gauge registered under its chip name); empty if none.
guard_find() {
	GUARD_PS=
	if [ -e "$R/sys/class/power_supply/battery/capacity" ]; then
		GUARD_PS=$R/sys/class/power_supply/battery
		return
	fi
	for gp in "$R"/sys/class/power_supply/*; do
		gy=
		read -r gy 2>/dev/null < "$gp/type"
		if [ "$gy" = Battery ]; then GUARD_PS=$gp; return; fi
	done
}

# The SoC's on-die sensors besides CPU and GPU (tsens): stock throttles them from 95-100 C, so they share the CPU's
# levels; any zone not named here is a board sensor.
ZONE_DIE="aoss0-thermal aoss1-thermal wlan-thermal video-thermal mem-thermal q6-hvx-thermal camera-thermal compute-thermal npu-thermal"
# MZC = the class of zone type $1: gpu (the GPU's own sensors), cpu (cores, clusters), die (the SoC's other
# on-die sensors, ZONE_DIE), battery (the fuel gauge's zone: judged by the battery rules, which read the same
# sensor), fan (the kernel's fan zone: the highest 5 s mean of the other sensors, which drives the fan; recorded in
# the sample, never judged, since the sensors it averages are judged themselves) or other (a board sensor).
mon_zclass() {
	case $1 in
	*gpu*) MZC=gpu ;;
	cpu*|cluster*) MZC=cpu ;;
	bq27*|battery*) MZC=battery ;;
	fan-thermal) MZC=fan ;;
	*)
		MZC=other
		for mzd in $ZONE_DIE; do [ "$1" = "$mzd" ] && MZC=die; done
		;;
	esac
}

# mon_read: one reading of everything the rules use. Reads only.
mon_read() {
	guard_find
	MB_PS=$GUARD_PS
	MB_CAP=
	MB_TEMP=
	MB_CUR=
	MB_ST=
	if [ -n "$MB_PS" ]; then
		guard_val "$MB_PS/capacity" && MB_CAP=$GV
		guard_val "$MB_PS/temp" && MB_TEMP=$GV
		mr=
		read -r mr _ 2>/dev/null < "$MB_PS/current_now"
		mon_int "$mr" && MB_CUR=$MI
		read -r MB_ST _ 2>/dev/null < "$MB_PS/status"
	fi
	# Thermal zones: the hottest one and those at the hard (MZ_HARD) and stop (MZ_STOP) level of their class.
	MZ_N=0
	MZ_FAN=
	MZ_HOT=
	MZ_HOTV=
	MZ_HARD=
	MZ_HARDV=
	MZ_STOP=
	for mz in "$R"/sys/class/thermal/thermal_zone*; do
		mt=
		read -r mt _ 2>/dev/null < "$mz/temp" || continue
		mon_int "$mt" || continue
		mzv=$MI
		mzt=
		read -r mzt _ 2>/dev/null < "$mz/type"
		mzt=${mzt:-${mz##*/}}
		mon_zclass "$mzt"
		[ "$MZC" = battery ] && continue
		if [ "$MZC" = fan ]; then MZ_FAN=$mzv; continue; fi
		MZ_N=$((MZ_N + 1))
		if [ -z "$MZ_HOTV" ] || [ "$mzv" -gt "$MZ_HOTV" ]; then MZ_HOT=$mzt; MZ_HOTV=$mzv; fi
		case $MZC in
		cpu|gpu|die) mh=$ZONE_HARD_CPU; ms=$ZONE_STOP_CPU ;;
		*) mh=$ZONE_HARD_OTHER; ms=$ZONE_STOP_OTHER ;;
		esac
		if [ "$mzv" -ge "$mh" ]; then
			MZ_HARD="$MZ_HARD $mzt:$mzv"
			if [ -z "$MZ_HARDV" ] || [ "$mzv" -gt "$MZ_HARDV" ]; then MZ_HARDV=$mzv; fi
		elif [ "$mzv" -ge "$ms" ]; then
			MZ_STOP="$MZ_STOP $mzt:$mzv"
		fi
	done
	MZ_HARD=${MZ_HARD# }
	MZ_STOP=${MZ_STOP# }
	# The fan (hwmon pwmfan): rpm and pwm.
	MF_RPM=
	MF_PWM=
	for mh in "$R"/sys/class/hwmon/hwmon*; do
		mn=
		read -r mn _ 2>/dev/null < "$mh/name"
		[ "$mn" = pwmfan ] || continue
		mr=
		read -r mr _ 2>/dev/null < "$mh/fan1_input"
		mon_int "$mr" && MF_RPM=$MI
		mr=
		read -r mr _ 2>/dev/null < "$mh/pwm1"
		mon_int "$mr" && MF_PWM=$MI
		break
	done
	# The charger's keepalive status (the charger driver's own guard): mode, charge state (0..4 = charging),
	# temperature (0.1 C) and voltage (uV) as the driver last saw them.
	MC_MODE=
	MC_STATE=
	MC_T=
	MC_V=
	for mk in "$R"/sys/bus/spmi/drivers/quest2-charger-status/*/charger_keepalive; do
		[ -r "$mk" ] || continue
		while read -r mck mcv _; do
			case $mck in
			mode) MC_MODE=$mcv ;;
			charge_state) mon_int "$mcv" && MC_STATE=$MI ;;
			temp_0.1C) mon_int "$mcv" && MC_T=$MI ;;
			voltage_uV) mon_int "$mcv" && MC_V=$MI ;;
			esac
		done 2>/dev/null < "$mk"
		break
	done
	# The kernel-log counters (klog).
	MK_OK=
	MK_OOPS=0
	MK_TRIP=0
	MK_LCDBF=0
	MK_GENI=0
	MK_LCDBR=0
	mkl=
	if read -r mkl 2>/dev/null < "$R/tmp/oqvr/log/klog.count"; then
		MK_OK=1
		for mkw in $mkl; do
			mon_int "${mkw#*=}" || continue
			case $mkw in
			oops=*) MK_OOPS=$MI ;;
			trip=*) MK_TRIP=$MI ;;
			lcdbf=*) MK_LCDBF=$MI ;;
			geni=*) MK_GENI=$MI ;;
			lcdbr=*) MK_LCDBR=$MI ;;
			esac
		done
	fi
	# The host's last heartbeat (uptime s) as the dead-man accepted it: plain digits only, else none.
	MH_HB=
	mhl=
	read -r mhl 2>/dev/null < "$R/tmp/oqvr/boot-deadline"
	for mhw in $mhl; do
		case $mhw in
		heartbeat=*) to_num "${mhw#heartbeat=}" && MH_HB=$NUM ;;
		esac
	done
	MCL=none
	mon_client_alive && MCL=running
}

# mon_init: the rule state.
mon_init() {
	MON_T0=$UP
	MB_LAST=$UP
	MZ_LAST=$UP
	MS_BHOT=0
	MS_BLOW=0
	MS_ZHARD=0
	MS_CHG=0
	MS_FAN=0
	MS_ZSTATE=idle
	MS_ZSTOP_AT=
	MS_ZREF=
	MS_NOTE=
	MS_GENI=0
	MS_LCDBR=0
	MS_KOK=
	MS_BAT=
	MS_ZONES=
}

# mon_note KEY TEXT: log TEXT once while the condition KEY holds (mon_clear KEY re-arms it).
mon_note() {
	case " $MS_NOTE " in
	*" $1 "*) return ;;
	esac
	MS_NOTE="$MS_NOTE $1"
	log "monitor: $2"
}
mon_clear() {
	case " $MS_NOTE " in
	*" $1 "*)
		mn=
		for mk in $MS_NOTE; do [ "$mk" = "$1" ] || mn="$mn $mk"; done
		MS_NOTE=${mn# }
		[ -n "$2" ] && log "monitor: $2"
		;;
	esac
	return 0
}

# mon_ret_hold KEY REASON: the return of the Oops and hard-zone rules. On its own (MON_HOLD empty) the headset
# returns (MON_RET). With a host driving the boot (MON_HOLD=1) and its heartbeat fresh (MH_HB at most
# MON_HB_FRESH s old, not ahead of the uptime) it holds: MON_HELD = the reason, the client stops, the reason is
# logged once while it lasts; the host keeps reading and does the return itself. With no fresh heartbeat the
# host is gone: return, as on its own.
mon_ret_hold() {
	[ -n "$MON_RET" ] && return 0
	if [ "$MON_HOLD" = 1 ] && [ -n "$MH_HB" ] && [ "$MH_HB" -le "$UP" ] && [ $((UP - MH_HB)) -le "$MON_HB_FRESH" ]; then
		MON_HELD=${MON_HELD:-$2}
		mon_note "hold_$1" "HOLD (host mode: the host returns, not the headset; its heartbeat $((UP - MH_HB))s old): $2; the client stops"
	elif [ "$MON_HOLD" = 1 ]; then
		MON_RET="$2 (host mode, no host heartbeat in ${MON_HB_FRESH}s: last ${MH_HB:-none})"
	else
		MON_RET=$2
	fi
	return 0
}

# The rules, in the order of their weight. MON_RET (the first reason wins) = return; MON_STOP = stop the client;
# MON_HELD = a return held in host mode (mon_ret_hold).
mon_eval() {
	MON_RET=
	MON_STOP=
	MON_HELD=
	MON_WARN=
	# Battery. Nothing charges the battery under Linux apart from the capped keepalive, and lithium-ion cells
	# must not run hot or flat: Android can charge and cool it.
	if [ -n "$MB_PS" ]; then
		[ "$MS_BAT" = "$MB_PS" ] || log "monitor: battery ${MB_PS##*/}: warn at $BAT_WARN_TEMP, stop the client at $BAT_STOP_TEMP, return after $BAT_READS reads above $BAT_RET_TEMP (0.1 C) or below $BAT_RET_CAP %"
		MS_BAT=$MB_PS
	fi
	if [ -n "$MB_CAP$MB_TEMP" ]; then
		MB_LAST=$UP
		mon_clear gauge "battery readable again"
	fi
	if [ -n "$MB_TEMP" ] && [ "$MB_TEMP" -gt "$BAT_RET_TEMP" ]; then
		# Above 59.0 C, on BAT_READS reads in a row (one odd gauge sample does not end a session): the cell is
		# past its limit with the client already stopped at 58 C.
		MS_BHOT=$((MS_BHOT + 1))
		log "monitor: battery temp $MB_TEMP > $BAT_RET_TEMP (0.1 C) (read $MS_BHOT of $BAT_READS)"
		[ "$MS_BHOT" -ge "$BAT_READS" ] && MON_RET="battery temp $MB_TEMP > $BAT_RET_TEMP (0.1 C) on $BAT_READS reads in a row"
	elif [ -n "$MB_TEMP" ]; then
		[ "$MS_BHOT" -gt 0 ] && log "monitor: battery temp $MB_TEMP back within $BAT_RET_TEMP (0.1 C)"
		MS_BHOT=0
	fi
	if [ -n "$MB_TEMP" ] && [ "$MB_TEMP" -ge "$BAT_STOP_TEMP" ]; then
		# At 58.0 C stop the client: the load is what heats the battery; shedding it comes before the return.
		mon_note batstop "battery temp $MB_TEMP >= $BAT_STOP_TEMP (0.1 C): the client stops and is not restarted by itself"
		[ "$MCL" = running ] && MON_STOP="battery temp $MB_TEMP >= $BAT_STOP_TEMP (0.1 C)"
	elif [ -n "$MB_TEMP" ] && [ "$MB_TEMP" -lt $((BAT_STOP_TEMP - 20)) ]; then
		mon_clear batstop "battery temp $MB_TEMP back under $BAT_STOP_TEMP (0.1 C)"
	fi
	if [ -n "$MB_TEMP" ] && [ "$MB_TEMP" -ge "$BAT_WARN_TEMP" ]; then
		# At 53.0 C a warning only, once while it holds (MON_WARN: the monitor writes it to the kernel log at
		# the error level, so it reaches the console); nothing stops.
		case " $MS_NOTE " in
		*" batwarn "*) ;;
		*)
			MS_NOTE="$MS_NOTE batwarn"
			MON_WARN="battery temp $MB_TEMP >= $BAT_WARN_TEMP (0.1 C): a warning only; the client stops at $BAT_STOP_TEMP, the return follows above $BAT_RET_TEMP"
			;;
		esac
	elif [ -n "$MB_TEMP" ] && [ "$MB_TEMP" -lt $((BAT_WARN_TEMP - 10)) ]; then
		mon_clear batwarn "battery temp $MB_TEMP back under $BAT_WARN_TEMP (0.1 C)"
	fi
	if [ -n "$MB_CAP" ] && [ "$MB_CAP" -lt "$BAT_RET_CAP" ]; then
		# Below 25 % on BAT_READS reads in a row: the session floor; the cell charges in Android only.
		MS_BLOW=$((MS_BLOW + 1))
		log "monitor: battery capacity $MB_CAP % < $BAT_RET_CAP % (read $MS_BLOW of $BAT_READS)"
		[ "$MS_BLOW" -ge "$BAT_READS" ] && [ -z "$MON_RET" ] && MON_RET="battery capacity $MB_CAP % < $BAT_RET_CAP % on $BAT_READS reads in a row"
	elif [ -n "$MB_CAP" ]; then
		[ "$MS_BLOW" -gt 0 ] && log "monitor: battery capacity $MB_CAP % back within $BAT_RET_CAP %"
		MS_BLOW=0
		# Below 30 %: a warning only, for the user; nothing stops.
		if [ "$MB_CAP" -lt "$BAT_WARN_CAP" ]; then
			mon_note cap30 "battery capacity $MB_CAP % < $BAT_WARN_CAP %: the return to Android follows below $BAT_RET_CAP %"
		else
			mon_clear cap30
		fi
	fi
	# The gauge unreadable for GAUGE_BLIND s: the battery rules above are blind, so go back where the
	# battery is looked after.
	if [ -z "$MB_CAP$MB_TEMP" ]; then
		mon_note gauge "battery unreadable (${MB_PS:-no battery supply}); return after ${GAUGE_BLIND}s without a reading"
		[ $((UP - MB_LAST)) -ge "$GAUGE_BLIND" ] && [ -z "$MON_RET" ] &&
			MON_RET="battery unreadable for $((UP - MB_LAST))s"
	fi
	# Thermal zones. The kernel's own trips run the fan and throttle CPU and GPU (CPU 90 C, GPU 85 C); the
	# stop levels (CPU/GPU/die 85 C, board 70 C) are only logged. At the hard level (CPU/GPU/die 90 C, board 75 C)
	# on ZONE_READS reads the client stops; the return follows if, once the client is gone or ZONE_SETTLE s
	# have passed, a zone is still at its hard level, or later at it and ZONE_RISE above the reference
	# taken then (the heat does not come from our load). If the zones fall back, the headset stays up with
	# the client stopped.
	if [ "$MZ_N" -gt 0 ]; then
		MZ_LAST=$UP
		mon_clear zones "thermal zones readable again"
		[ "$MS_ZONES" = 1 ] || log "monitor: $MZ_N thermal zones: log at $ZONE_STOP_CPU/$ZONE_STOP_OTHER, act at $ZONE_HARD_CPU/$ZONE_HARD_OTHER (cpu,gpu,die/board, milli-C)"
		MS_ZONES=1
	else
		# No zone readable for ZONE_BLIND s: the heat rules are blind.
		mon_note zones "no thermal zone readable; return after ${ZONE_BLIND}s without one"
		[ $((UP - MZ_LAST)) -ge "$ZONE_BLIND" ] && [ -z "$MON_RET" ] &&
			MON_RET="no thermal zone readable for $((UP - MZ_LAST))s"
	fi
	if [ -n "$MZ_STOP" ]; then
		mon_note zstop "zone at its stop level (logged only; the kernel throttles): $MZ_STOP"
	elif [ -z "$MZ_HARD" ]; then
		mon_clear zstop
	fi
	if [ -n "$MZ_HARD" ]; then
		MS_ZHARD=$((MS_ZHARD + 1))
	else
		MS_ZHARD=0
	fi
	case $MS_ZSTATE in
	idle)
		if [ "$MS_ZHARD" -ge "$ZONE_READS" ]; then
			# At the hard level on ZONE_READS reads: shed our load first.
			log "monitor: zone at its hard level on $MS_ZHARD reads: $MZ_HARD; the client stops"
			MS_ZSTATE=stopped
			MS_ZSTOP_AT=$UP
			[ "$MCL" = running ] && MON_STOP="zone at its hard level: $MZ_HARD"
		elif [ -n "$MZ_HARD" ]; then
			log "monitor: zone at its hard level (read $MS_ZHARD of $ZONE_READS): $MZ_HARD"
		fi
		;;
	stopped)
		if [ "$MCL" != running ] || [ $((UP - MS_ZSTOP_AT)) -ge "$ZONE_SETTLE" ]; then
			if [ -n "$MZ_HARD" ]; then
				# Still at the hard level without our load: the heat is not ours to remove.
				mon_ret_hold zone "zone still at its hard level with the client stopped: $MZ_HARD"
			else
				MS_ZREF=${MZ_HOTV:-0}
				MS_ZSTATE=watch
				log "monitor: zones under their hard level with the client stopped (hottest ${MZ_HOT:-?} ${MZ_HOTV:-?}); reference $MS_ZREF"
			fi
		elif [ "$MCL" = running ]; then
			# The client has not ended yet: keep asking (one signal per pid, never SIGKILL).
			MON_STOP="zone at its hard level: ${MZ_HARD:-earlier}"
		fi
		;;
	watch)
		if [ -n "$MZ_HARD" ] && [ "$MZ_HARDV" -ge $((MS_ZREF + ZONE_RISE)) ]; then
			# Hard and rising with the client stopped: the heat does not come from our load.
			mon_ret_hold zone "zone at its hard level and rising with the client stopped: $MZ_HARD (reference $MS_ZREF)"
		elif [ "$MS_ZHARD" -ge "$ZONE_READS" ]; then
			# Hard again on ZONE_READS reads with the client stopped: not our load either.
			mon_ret_hold zone "zone back at its hard level with the client stopped: $MZ_HARD"
		elif [ -z "$MZ_HARD$MZ_STOP" ]; then
			log "monitor: zones under their stop levels again; the hard-level rule re-armed"
			MS_ZSTATE=idle
		fi
		;;
	esac
	# Charging outside the charger driver's own guard (10.0-52.0 C, <= 4.40 V), on CHG_READS reads while the
	# gauge reports Charging: the driver's guard has failed; lithium-ion cells must not charge outside it.
	if [ "$MC_MODE" = keepalive ] && [ -n "$MC_STATE" ] && [ "$MC_STATE" -le 4 ] && [ "$MB_ST" = Charging ]; then
		mct=${MC_T:-$MB_TEMP}
		if [ -z "$mct" ] || [ "$mct" -lt "$CHG_TEMP_MIN" ] || [ "$mct" -gt "$CHG_TEMP_MAX" ] ||
		   { [ -n "$MC_V" ] && [ "$MC_V" -gt "$CHG_VMAX" ]; }; then
			MS_CHG=$((MS_CHG + 1))
			log "monitor: charging outside the guard (state $MC_STATE, temp ${mct:-?} (0.1 C), ${MC_V:-?} uV) (read $MS_CHG of $CHG_READS)"
			[ "$MS_CHG" -ge "$CHG_READS" ] && [ -z "$MON_RET" ] &&
				MON_RET="charging outside 10.0-52.0 C / 4.40 V (temp ${mct:-?} (0.1 C), ${MC_V:-?} uV)"
		else
			MS_CHG=0
		fi
	else
		MS_CHG=0
	fi
	# Kernel-log faults (counted since boot by the kernel log follower).
	if [ -z "$MK_OK" ]; then
		mon_note klog "kernel-log counters unavailable (the follower is not running): the Oops, gauge and supply rules are blind"
	else
		mon_clear klog "kernel-log counters available"
		# A gauge configuration write was attempted: the fuel gauge must never be reconfigured.
		[ "$MK_TRIP" -gt 0 ] && [ -z "$MON_RET" ] && MON_RET="fuel-gauge write tripwire in the kernel log ($MK_TRIP)"
		# A panel bias supply fault: the kernel may no longer be in control of the panel's supplies.
		[ "$MK_LCDBF" -gt 0 ] && [ -z "$MON_RET" ] && MON_RET="panel supply fault in the kernel log ($MK_LCDBF)"
		# An Oops or BUG: the kernel kept running but may no longer be in control; stop the client, then return
		# (host mode: hold, the host returns).
		[ "$MK_OOPS" -gt 0 ] && mon_ret_hold oops "kernel Oops/BUG in the kernel log ($MK_OOPS)"
		# Logged only: gauge bus errors (the gauge-unreadable rule covers them) and the supply driver's
		# refusals.
		if [ "$MK_GENI" -gt "$MS_GENI" ]; then
			log "monitor: gauge bus error lines in the kernel log: $MK_GENI (logged only)"
			MS_GENI=$MK_GENI
		fi
		if [ "$MK_LCDBR" -gt "$MS_LCDBR" ]; then
			log "monitor: panel supply refusal lines in the kernel log: $MK_LCDBR (logged only; the driver did not switch on)"
			MS_LCDBR=$MK_LCDBR
		fi
	fi
	# The fan reads 0 rpm at full pwm on FAN_READS reads: logged only (the temperature rules act on the
	# consequence).
	# The fan zone at exactly 70.000 C while every sensor reads lower is the fan sensor's fail-safe (a sensor it
	# averages went unreadable or its sampling stopped): the fan runs at full speed; logged only.
	if [ "$MZ_FAN" = 70000 ] && [ -n "$MZ_HOTV" ] && [ "$MZ_HOTV" -lt 70000 ]; then
		mon_note fanfs "fan zone at 70.000 C with every sensor lower (hottest ${MZ_HOT:-?} $MZ_HOTV): the fan sensor's fail-safe, fan at full speed (logged only)"
	else
		mon_clear fanfs
	fi
	if [ "$MF_PWM" = 255 ] && [ "$MF_RPM" = 0 ]; then
		MS_FAN=$((MS_FAN + 1))
		[ "$MS_FAN" -ge "$FAN_READS" ] && mon_note fan "fan at pwm 255 reads 0 rpm (logged only)"
	else
		MS_FAN=0
		mon_clear fan "fan rpm back (${MF_RPM:-?} at pwm ${MF_PWM:-?})"
	fi
	# Out of the hard-zone hold (zones under their hard level), the note re-arms.
	[ -z "$MZ_HARD" ] && mon_clear hold_zone "zones under their hard level: the hold of the hard-zone rule ends"
	[ -n "$MON_RET" ] && MON_STOP=${MON_STOP:-$MON_RET}
	# A held return: the client stops (one ask per pass while it runs, as the stop rules do).
	[ -z "$MON_RET" ] && [ -n "$MON_HELD" ] && [ "$MCL" = running ] && MON_STOP=${MON_STOP:-$MON_HELD}
	return 0
}

# MON_SAMPLE = one line for the logs (about 100 bytes).
mon_sample() {
	MON_SAMPLE="mon t=$UP bat=${MB_CAP:-?}% T=${MB_TEMP:-?} I=${MB_CUR:-?} st=${MB_ST:-?} zmax=${MZ_HOT:-?}:${MZ_HOTV:-?} fan=${MF_RPM:-?}/${MF_PWM:-?}${MZ_FAN:+ fanz=$MZ_FAN} chg=${MC_STATE:-?} client=$MCL k=$MK_OOPS/$MK_TRIP/$MK_LCDBF/$MK_GENI/$MK_LCDBR z=$MS_ZSTATE${MON_HELD:+ held=1}"
}

# MON_STATE = one line for the in-headset menus (MON_STATE_FILE): what the rules decided this pass, for the user to
# see. It is an output only: it decides nothing and changes no rule. The words:
#   level=none|warn|stop|held|return t=UPTIME bat=CAPACITY T=BATTERY_0.1C zmax=ZONE:MILLI_C why=KEY reason=TEXT
# return  the return to Android follows now (MON_RET)
# held    host mode: a return held, the host returns (MON_HELD)
# stop    the client is stopped (or being stopped) by a rule: the battery at its stop level, or a zone at its
#         hard level until the zones are back under their stop levels
# warn    a level that only warns or counts towards a stop or return: the battery at its warn level or above its
#         return level for fewer reads than needed, the capacity under its warn or return level, the gauge or every
#         zone unreadable, a zone at its stop level or a first read at its hard level, the fan stopped at full pwm
# none    nothing of the above
# why: return, held, batstop, zone, battemp, batlow, cap, gauge, zones, zhard, zstop, fan, none (the first that
# holds, in that order); reason: the rule's text (may contain blanks; always last).
mon_state() {
	ms_l=none
	ms_w=none
	ms_r=
	if [ -n "$MON_RET" ]; then
		ms_l=return ms_w=return ms_r=$MON_RET
	elif [ -n "$MON_HELD" ]; then
		ms_l=held ms_w=held ms_r=$MON_HELD
	elif [ -n "$MB_TEMP" ] && [ "$MB_TEMP" -ge "$BAT_STOP_TEMP" ]; then
		ms_l=stop ms_w=batstop ms_r="battery temp $MB_TEMP >= $BAT_STOP_TEMP (0.1 C)"
	elif [ "$MS_ZSTATE" != idle ]; then
		ms_l=stop ms_w=zone ms_r="zone at its hard level (${MZ_HARD:-under it now; hottest ${MZ_HOT:-?}:${MZ_HOTV:-?}}): the client stays stopped"
	elif [ "$MS_BHOT" -gt 0 ]; then
		ms_l=warn ms_w=battemp ms_r="battery temp $MB_TEMP > $BAT_RET_TEMP (0.1 C) (read $MS_BHOT of $BAT_READS)"
	elif [ "$MS_BLOW" -gt 0 ]; then
		ms_l=warn ms_w=batlow ms_r="battery capacity $MB_CAP % < $BAT_RET_CAP % (read $MS_BLOW of $BAT_READS)"
	else
		case " $MS_NOTE " in
		*" batwarn "*) ms_l=warn ms_w=battemp ms_r="battery temp ${MB_TEMP:-?} >= $BAT_WARN_TEMP (0.1 C)" ;;
		*" cap30 "*) ms_l=warn ms_w=cap ms_r="battery capacity ${MB_CAP:-?} % < $BAT_WARN_CAP %" ;;
		*" gauge "*) ms_l=warn ms_w=gauge ms_r="battery unreadable for $((UP - MB_LAST))s (return at ${GAUGE_BLIND}s)" ;;
		*" zones "*) ms_l=warn ms_w=zones ms_r="no thermal zone readable for $((UP - MZ_LAST))s (return at ${ZONE_BLIND}s)" ;;
		*)
			if [ -n "$MZ_HARD" ]; then
				ms_l=warn ms_w=zhard ms_r="zone at its hard level (read $MS_ZHARD of $ZONE_READS): $MZ_HARD"
			elif [ -n "$MZ_STOP" ]; then
				ms_l=warn ms_w=zstop ms_r="zone at its stop level: $MZ_STOP"
			else
				case " $MS_NOTE " in
				*" fan "*) ms_l=warn ms_w=fan ms_r="the fan reads 0 rpm at full pwm" ;;
				esac
			fi
			;;
		esac
	fi
	MON_STATE="level=$ms_l t=$UP bat=${MB_CAP:-?} T=${MB_TEMP:-?} zmax=${MZ_HOT:-?}:${MZ_HOTV:-?} why=$ms_w reason=${ms_r:-none}"
}
# END monitor

# The monitor's actions (outside the tested block).
mon_client_alive() { [ -x "$R/bin/oqvr-client" ] && oqvr-client alive 2>/dev/null; }
mon_act_stop() {
	sleep_wake "monitor: $1" 0
	if [ -x "$R/bin/oqvr-client" ]; then
		oqvr-client stop "monitor: $1" > /dev/null 2>&1 < /dev/null &
	else
		log "monitor: no oqvr-client; nothing to stop ($1)"
	fi
}
# The return: the client stop first (bounded wait), then the record (reason and the last samples to pmsg and
# the kernel log), then warm_return, which never returns.
mon_act_return() {
	log "monitor: RETURN: $1"
	mon_act_stop "$1"
	mw=0
	while [ "$mw" -lt "$MON_STOP_WAIT" ] && mon_client_alive; do
		sleep 1
		mw=$((mw + 1))
	done
	uptime_s
	[ "$mw" -gt 0 ] && log "monitor: waited ${mw}s for the client"
	tail -n "$MON_KEEP" "$LOGDIR/monitor" 2>/dev/null | while IFS= read -r ml; do
		log "monitor: last $ml"
		pmsg_put "last $ml"
	done
	pmsg_put "monitor return: $1"
	warm_return "monitor: $1"
}

monitor() {
	trap '' HUP INT TERM
	uptime_s
	mon_init
	mon_n=0
	mon_bytes=0
	mon_held=
	MON_STATE_FILE=$R/tmp/oqvr/monitor/state
	mkdir -p "$R/tmp/oqvr/monitor" 2>/dev/null
	log "monitor: every ${MON_PERIOD}s; samples in $LOGDIR/monitor, every ${MON_PMSG_EVERY}th to pmsg; the menus' state line in $MON_STATE_FILE"
	[ "$MON_HOLD" = 1 ] && log "monitor: host mode: the Oops and hard-zone rules stop the client and hold (the host returns) while its heartbeat is at most ${MON_HB_FRESH}s old; every other rule as on its own"
	echo "$UP" 2>/dev/null > "$R/tmp/oqvr/boot-mon-alive"
	while :; do
		uptime_s
		mon_read
		mon_eval
		mon_sample
		echo "$MON_SAMPLE" 2>/dev/null >> "$LOGDIR/monitor"
		# The menus' state line: written whole, then renamed, so a reader never sees half a line.
		mon_state
		echo "$MON_STATE" 2>/dev/null > "$MON_STATE_FILE.new" && mv -f "$MON_STATE_FILE.new" "$MON_STATE_FILE" 2>/dev/null
		mon_bytes=$((mon_bytes + ${#MON_SAMPLE} + 1))
		if [ "$mon_bytes" -gt "$MONLOG_MAX" ]; then
			mv -f "$LOGDIR/monitor" "$LOGDIR/monitor.1" 2>/dev/null
			mon_bytes=0
		fi
		[ $((mon_n % MON_PMSG_EVERY)) -eq 0 ] && pmsg_put "$MON_SAMPLE"
		# A status line every 60 passes (~10 min) for the kernel log.
		[ $((mon_n % 60)) -eq 0 ] && log "$MON_SAMPLE"
		mon_n=$((mon_n + 1))
		# The pass is done: the watchdog petter pets only while this stamp is fresh (PET_MON_STALE).
		echo "$UP" 2>/dev/null > "$R/tmp/oqvr/boot-mon-alive"
		[ -n "$MON_RET" ] && mon_act_return "$MON_RET"
		# A held return (host mode): its reason once to pmsg, for the record after the host's return.
		if [ -n "$MON_HELD" ] && [ "$MON_HELD" != "$mon_held" ]; then
			pmsg_put "monitor hold: $MON_HELD"
		fi
		mon_held=$MON_HELD
		[ -n "$MON_WARN" ] && logk "monitor: WARNING: $MON_WARN"
		if [ -n "$MON_STOP" ]; then
			log "monitor: client stop: $MON_STOP"
			mon_act_stop "$MON_STOP"
		fi
		sleep "$MON_PERIOD"
	done
}

uptime_s
INIT_UP=$UP
log "reached $(uname -r)"
# LED code time divisor: 1 on the device; test mode only may speed the code up.
LC_DIV=1
if [ -n "$R" ] && to_num "$OQVR_TEST_LEDCODE_DIV" && [ "$NUM" -ge 1 ] && [ "$NUM" -le 1000 ]; then
	LC_DIV=$NUM
fi
led_stage red
led_worker &
echo $! > "$R/tmp/led.pid"

# oqvr_boot_deadman=SECONDS on the kernel cmdline (last one wins), clamped to
# DEADMAN_MIN..DEADMAN_MAX; empty or non-numeric -> default; more than 6 digits -> max.
# Not on the cmdline: 0, the dead-man is off.
DEADMAN=
dm_set=
set -f
for arg in $(cat "$R/proc/cmdline" 2>/dev/null); do
	case $arg in
	oqvr_boot_deadman=*) DEADMAN=${arg#oqvr_boot_deadman=}; dm_set=1 ;;
	esac
done
set +f
case $dm_set:$DEADMAN in
:*) DEADMAN=0 ;;
1:|1:*[!0-9]*) DEADMAN=$DEADMAN_DEFAULT ;;
*)
	if to_num "$DEADMAN"; then
		DEADMAN=$NUM
		[ "$DEADMAN" -lt "$DEADMAN_MIN" ] && DEADMAN=$DEADMAN_MIN
		[ "$DEADMAN" -gt "$DEADMAN_MAX" ] && DEADMAN=$DEADMAN_MAX
	else
		DEADMAN=$DEADMAN_MAX
	fi
	;;
esac
# /tmp/oqvr/boot-deadman always exists (timeout=0: off): tools/dev and oqvr-ssh read it to tell this init from
# others, and the loop always runs for the return request.
deadman &
echo "timeout=$DEADMAN pid=$!" > "$R/tmp/oqvr/boot-deadman"
if [ "$DEADMAN" -eq 0 ]; then
	log "dead-man off (no oqvr_boot_deadman= on the cmdline): no reset for a missing host heartbeat; return requests still handled (pid $!)"
else
	log "dead-man armed: watchdog reset ${DEADMAN}s after the last heartbeat (/tmp/oqvr/boot-heartbeat; none yet: uptime ${DEADMAN}s) (pid $!)"
fi
# The kernel log follower first (the monitor reads its counters), then the monitor. /tmp/kernel.log is bounded
# (KLOG_MAX, one older file) only when the headset runs on its own: a host-driven boot keeps the whole log in
# one file, since the host's reads count kernel-log lines since boot in it.
[ -n "$dm_set" ] && KLOG_MAX=0
# Host mode: the monitor holds (no return) on the Oops and hard-zone rules; the host returns (see the monitor).
MON_HOLD=
[ -n "$dm_set" ] && MON_HOLD=1
klog &
echo $! > "$R/tmp/klog.pid"
monitor &
echo $! > "$R/tmp/monitor.pid"
# The mode: oqvr_boot_deadman= on the command line = a host drives this boot (it brings the peripherals up step by
# step); without it the headset runs on its own: once the USB shell is up, oqvr-bringup brings the peripherals up
# from the plan in the initramfs (below). Both get the same monitor, logs, USB shell and way back to Android.
if [ -n "$dm_set" ]; then MODE=host; else MODE=autonomous; fi
echo "$MODE" > "$R/tmp/oqvr/boot-mode"
stage init ok "mode=$MODE release=$(uname -r)"
# The user's USB shell switch, off by default (autonomous boots that carry the user's settings only; they arrive
# with the initramfs, in /etc/oqvr/user): the shell only if usb_shell reads `on`. An app launch names the settings in
# the handoff's manifest (user_bundle): if they were expected but are missing, or the initramfs did not unpack, the
# switch cannot be read and the shell stays off.
USB_SHELL=on
USB_SHELL_WHY="the user's setting (/etc/oqvr/user/usb_shell)"
USB_SHELL_READY="the user's setting"
USER_EXPECTED=
[ "$MODE" = autonomous ] && grep -q '"user_bundle"' "$R/sys/kernel/quest2_handoff/manifest" 2>/dev/null && USER_EXPECTED=1
if [ -n "$USER_EXPECTED" ] && { [ ! -d "$R/etc/oqvr/user" ] || dmesg 2>/dev/null | grep -q 'Initramfs unpacking failed'; }; then
	USB_SHELL=off
	USB_SHELL_WHY="the launch's user settings did not arrive (/etc/oqvr/user missing or the initramfs did not unpack)"
	USB_SHELL_READY="the user's settings did not arrive"
elif [ "$MODE" = autonomous ] && [ -d "$R/etc/oqvr/user" ]; then
	us=
	read -r us 2>/dev/null < "$R/etc/oqvr/user/usb_shell"
	[ "$us" = on ] || USB_SHELL=off
fi

g=$R/config/usb_gadget/qkx
mkdir -p "$g/strings/0x409" "$g/configs/c.1/strings/0x409" "$g/functions/ecm.usb0"
echo 0x1d6b > "$g/idVendor"
echo 0x0105 > "$g/idProduct"
echo QKX-RAM > "$g/strings/0x409/serialnumber"
echo quest2-kexec > "$g/strings/0x409/manufacturer"
echo 'RAM-only USB Ethernet shell' > "$g/strings/0x409/product"
echo 'ECM' > "$g/configs/c.1/strings/0x409/configuration"
echo 250 > "$g/configs/c.1/MaxPower"
# Fixed MACs keep the host interface name stable across boots.
echo 02:51:4b:58:00:02 > "$g/functions/ecm.usb0/dev_addr"
echo 02:51:4b:58:00:01 > "$g/functions/ecm.usb0/host_addr"
ln -s "$g/functions/ecm.usb0" "$g/configs/c.1/ecm.usb0"

uptime_s
udc_deadline=$((UP + UDC_WAIT))
log "waiting up to ${UDC_WAIT}s for a UDC"
udc_list
log "udc: ${UDCS:-none}"
udc=
n=0
while :; do
	for c in "$R"/sys/class/udc/*; do
		[ -e "$c" ] || continue
		echo "${c##*/}" > "$g/UDC" && udc=$c && break 2
	done
	uptime_s
	[ "$UP" -ge "$udc_deadline" ] && break
	if [ $((n % 10)) -eq 0 ]; then
		udc_list
		log "waiting for UDC (udc: ${UDCS:-none})"
	fi
	n=$((n + 1))
	bootdone k
	sleep 1
done
uptime_s
NO_USB=
if [ -z "$udc" ]; then
	udc_list
	log "no UDC after ${UDC_WAIT}s (udc: ${UDCS:-none})"
	if [ "$MODE" = autonomous ]; then
		# Running on its own the headset does not need USB (the display, the monitor and the power key are the
		# way back): no reset. The code is played once in the background (the player logs the deferred probes
		# and the code, then hands the LEDs back) and the boot goes on without the gadget and the USB shell.
		stage usb FAIL "no UDC after ${UDC_WAIT}s; autonomous: LED code and log, no reset, no USB shell"
		echo starting 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
		ledcode_player 1 "$LEDCODE_CYCLES" &
		echo $! 2>/dev/null > "$R/tmp/oqvr/led-code.pid"
		log "no UDC: autonomous mode, no reset; LED code player $! (path 1, ${LEDCODE_CYCLES} cycles); no USB shell"
		NO_USB=1
	else
		stage usb FAIL "no UDC after ${UDC_WAIT}s"
		# The player logs the deferred probes (diag_deferred) and the code, then blinks it.
		ledcode_then_reset 1 "no UDC after ${UDC_WAIT}s"
	fi
fi
if [ -z "$NO_USB" ]; then
log "bound ${udc##*/}"
stage usb bound "${udc##*/}"
led_stage green
# Keep the DWC3 glue device out of runtime suspend.
echo on 2>/dev/null > "$udc/device/../power/control"

ifconfig lo 127.0.0.1 up
ifconfig usb0 10.42.0.2 netmask 255.255.255.0 up
cat > "$R/tmp/udhcpd.conf" <<EOC
interface usb0
start 10.42.0.1
end 10.42.0.1
max_leases 1
lease_file /tmp/udhcpd.leases
option subnet 255.255.255.0
option lease 86400
EOC
touch "$R/tmp/udhcpd.leases"
udhcpd "$R/tmp/udhcpd.conf"
# The shell listens on the USB link address only, never on 0.0.0.0: a network interface brought up
# later (Wi-Fi) must not expose it. The bind fails, and the loop retries, while usb0 lacks 10.42.0.2.
# oqvr_boot_console= on the command line asks for a login (root and the password whose hash oqvr-bringup installs; until
# then root is locked and nobody gets in). Any value means a login, so a misspelt word never opens the shell.
# Without it the shell is open, as host-driven sessions need it.
CONSOLE=/bin/sh
set -f
for arg in $(cat "$R/proc/cmdline" 2>/dev/null); do
	case $arg in oqvr_boot_console=*) CONSOLE=/bin/login; [ "$arg" = oqvr_boot_console=login ] || log "unknown $arg: login" ;; esac
done
set +f
if [ "$USB_SHELL" = off ]; then
	: > "$R/tmp/oqvr/usb-shell-off"
	stage usbshell off "$USB_SHELL_WHY: no telnet shell on the USB link"
else
	log "USB console: $CONSOLE"
	(while :; do telnetd -F -l $CONSOLE -b 10.42.0.2:23; log "telnetd exited ($?); restarting"; sleep 1; done) &
	echo $! > "$R/tmp/telnet.pid"
fi
fi

# Autonomous mode: the bring-up (oqvr-bringup, the generated plan in /etc/oqvr) in the background, once the USB shell is up
# (or there is no UDC: then without it); it never holds the init. A host-driven boot loads nothing here (the host brings
# the peripherals up step by step), and neither does an initramfs without a plan.
if [ "$MODE" = autonomous ] && [ -r "$R/etc/oqvr/bringup.plan" ]; then
	oqvr-bringup auto >> "$LOGDIR/bringup.log" 2>&1 &
	echo $! > "$R/tmp/oqvr/boot-bringup.pid"
	log "bring-up started: oqvr-bringup auto (pid $!, log $LOGDIR/bringup.log)"
fi

# The power key's soft sleep. oqvr_sleep_mode= on the command line (last one wins) is a comma list: `on` (or 1) starts
# it when the headset runs on its own; the others turn one of the hook's parts off (oqvr-sleep's header): noled (the
# blue sleep colour), noblank, noidle, nocue, nofan, nodpms (the display's power-off while asleep). Absent: not
# started. A host-driven boot never starts it here (the host runs its own; two daemons on one key would both act).
SLEEP_ARGS=
set -f
for arg in $(cat "$R/proc/cmdline" 2>/dev/null); do
	case $arg in oqvr_sleep_mode=*) SLEEP_ARGS=${arg#oqvr_sleep_mode=} ;; esac
done
set +f
SLEEP_ON=
if [ -n "$SLEEP_ARGS" ]; then
	sl_bad=
	set -f
	for w in $(echo "$SLEEP_ARGS" | tr ',' ' '); do
		case $w in
		on|1) SLEEP_ON=1 ;;
		noled) export OQVR_SLEEP_LED=0 ;;
		nodpms) export OQVR_SLEEP_DPMS=0 ;;
		noblank) export OQVR_SLEEP_BLANK=0 ;;
		noidle) export OQVR_SLEEP_CPUIDLE=0 ;;
		nocue) export OQVR_SLEEP_CUE=0 ;;
		nofan) export OQVR_SLEEP_FAN=0 ;;
		*) sl_bad="$sl_bad $w" ;;
		esac
	done
	set +f
	[ -n "$sl_bad" ] && log "power-key sleep: unknown oqvr_sleep_mode= words ignored:$sl_bad"
fi
if [ -z "$SLEEP_ON" ]; then
	log "power-key sleep: off (no oqvr_sleep_mode=on on the cmdline)"
elif [ "$MODE" != autonomous ]; then
	log "power-key sleep: not started (host mode: the host starts it)"
elif oqvr-sleepkey start >> "$LOGDIR/sleepkey.log" 2>&1; then
	stage sleepkey ok "oqvr_sleep_mode=$SLEEP_ARGS"
else
	stage sleepkey FAIL "oqvr-sleepkey start failed ($LOGDIR/sleepkey.log)"
fi

bootdone d

if [ -n "$NO_USB" ]; then
	log "ready: no USB shell (no UDC); running on its own"
	hold_forever
fi

# The host configures the gadget within a second or two of enumeration. If that has not happened
# USB_CFG_WAIT s after the bind (PHY/link failure, or simply no host: the device may be meant to run
# without a cable, reached over Wi-Fi + SSH), log it and keep waiting: a host plugged in later still
# gets the telnet shell. No reset and no LED code here, so the white ready stage is not held back.
# "suspended" counts too: the host may autosuspend the idle link afterwards.
uptime_s
cfg_deadline=$((UP + USB_CFG_WAIT))
last=
cfg_late=
while :; do
	st=
	read -r st 2>/dev/null < "$udc/state"
	if [ "$st" != "$last" ]; then
		log "UDC state: ${st:-unreadable}"
		last=$st
	fi
	case $st in
	configured|suspended) break ;;
	esac
	uptime_s
	if [ -z "$cfg_late" ] && [ "$UP" -ge "$cfg_deadline" ]; then
		cfg_late=1
		log "USB not configured ${USB_CFG_WAIT}s after bind (state ${st:-unreadable}); no reset: carrying on (telnet once a host configures the link; Wi-Fi + SSH otherwise)"
		stage usb no-host "state=${st:-unreadable}"
	fi
	sleep 1
done

led_stage green-hb
stage usb configured
uptime_s
if [ "$USB_SHELL" = off ]; then
	log "ready: USB link up, no shell ($USB_SHELL_READY)"
elif [ "$DEADMAN" -eq 0 ]; then
	log "ready: telnet 10.42.0.2 (dead-man off)"
else
	log "ready: telnet 10.42.0.2 (dead-man: reset ${DEADMAN}s after the last tools/dev heartbeat)"
fi
hold_forever
