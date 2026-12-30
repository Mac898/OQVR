# SPDX-License-Identifier: GPL-2.0-only
# The parts of the headset's long-running services both stages run, sourced by stage 1's oqvr-init-service (in the
# initramfs, until switch_root) and stage 2's oqvr-service (the root image, one systemd unit each): the status LED's
# worker (led_worker), the kernel log follower (klog) and the monitor (monitor). Derived, as oqvr-service, from the
# init of quest-kexec (GPL-2.0-only, see initramfs/README.md). Also the screen while no program has it (screen_worker).
# The sourcing program sets, before it sources this file: R (its root: empty on the headset, the test root in test
# mode), LOG_OUT (/dev/kmsg, or the test root's console.log), SVC_NAME (its name, the prefix of every log line) and
# SVC (the service's name); and defines the monitor's hooks:
#   mon_client_alive        0 while a client runs
#   mon_act_stop REASON     stop the client
#   mon_act_return REASON   the client stop, the record, then the stage's warm return (never returns)
#   mon_ready               once, before the first pass
#   mon_pass_done           after every finished pass
# Nothing here asks which stage it runs in: each program's hooks are its stage's.


# The monitor (the rules and the reason for each: the monitor block below). Battery temperatures in 0.1 C
# (power_supply units), zone temperatures in milli-C (thermal units). The battery levels apply to the pack's fuel
# gauge, which reads about 1.5 C above the pack's thermistor: about 1.5 C of extra margin.
MON_PERIOD=10
BAT_WARN_TEMP=530
BAT_STOP_TEMP=580
BAT_RET_TEMP=590
# The low-battery stop: the pack gauge's capacity under BAT_RET_CAP %, or its voltage under BAT_RET_MV mV, on BAT_READS
# reads in a row each. The voltage floor catches a gauge whose percentage reads high (worn or miscalibrated pack). Stock
# reports 0 % at its PMIC gauge's 3400 mV cutoff; the pack gauge reads about 20 mV above the PMIC at a 2 A load, so 3500 mV
# on the pack gauge stays above stock's cutoff. The warning sits at stock's 15 %, where its own 10 % warning clears.
BAT_WARN_CAP=15
BAT_RET_CAP=10
BAT_RET_MV=3500
BAT_READS=3
# Zone levels: CPU, GPU and the other on-die sensors (die: the SoC's tsens zones) log at ZONE_STOP_CPU, stop the client
# at ZONE_HARD_CPU and return at ZONE_RET_CPU; any other zone (board: a PMIC or board thermistor) logs and acts at the
# OTHER pair. The on-die levels are stock's: its kernel limits the CPU clock at 90 C and the GPU's at 95 C, takes a core
# offline at 110 C, and its system shuts down at 115 C. The host's limits (its session family) are the same numbers.
ZONE_RET_CPU=115000
ZONE_HARD_CPU=110000
ZONE_HARD_OTHER=75000
ZONE_STOP_CPU=95000
ZONE_STOP_OTHER=70000
ZONE_READS=2
ZONE_SETTLE=30
ZONE_RISE=1000
ZONE_BLIND=60
GAUGE_BLIND=300
# The charger driver's own guard: charging only at 10.0-45.0 C (it resumes at 12.0-43.0 C) and up to 4.40 V.
CHG_TEMP_MIN=100
CHG_TEMP_MAX=450
CHG_VMAX=4400000
CHG_READS=2
# The driver's last sample counts as old after two of its 30 s periods.
CHG_STALE=60
# A pause of charging is said to the user once it has lasted this long: the driver's pause for one bad sample is over
# after two good ones, 60 s, and so is an enable it has to write again.
CHG_PAUSE_TELL=90
FAN_READS=2
# Passes in a row without a new beat of the kernel log follower (KLOG_BEAT) before its counts are called stale.
MON_KLOG_READS=3
# Seconds a return waits for the client to end after the stop request (it never waits longer).
MON_STOP_WAIT=10
# Host mode: the hold of the Oops and hard-zone rules lasts only while the host's last heartbeat (as the dead-man
# accepted it, /tmp/oqvr/boot-deadline) is at most MON_HB_FRESH s old: three beats of the host's 60 s heartbeat loop.
# Without a fresh heartbeat nobody on the host is watching, so those rules return as on the headset's own.
MON_HB_FRESH=180
# Every MON_PMSG_EVERY-th sample goes to pmsg (30 s); a return writes the last MON_KEEP samples first.
MON_PMSG_EVERY=3
MON_KEEP=12
# A demonstration reading (mon_demo) counts for at most this many passes, then its file is removed.
MON_DEMO_PASSES=6
# RAM log bounds (bytes): the kernel log and the monitor log each keep one older file beside the current one.
KLOG_MAX=4194304
MONLOG_MAX=262144

log() { echo "$SVC_NAME: [${UP:-?}s] $SVC: $*" >> "$LOG_OUT" 2>/dev/null; }
# logk: a log line at the kernel's error level, for the return and reset lines the host checks in the pstore console
# after the return. A running client lowers the console level for its run (`dmesg -n 4`: only errors and worse are
# drawn); a line written at the default level is then still in the kernel log but never reaches a console, so not
# console-ramoops either. A test run (LOG_OUT a file) gets the plain line.
logk() {
	if [ "$LOG_OUT" = /dev/kmsg ]; then echo "<3>$SVC_NAME: [${UP:-?}s] $SVC: $*" > /dev/kmsg 2>/dev/null; else log "$*"; fi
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
# /tmp/oqvr holds the RAM state of both stages (stage 1 makes it and its link; switch_root carries both over).
mkdir -p "$LOGDIR" 2>/dev/null
# What the monitor's kernel-log rules live on, on a RAM disk of its own (stage 1 mounts it): a log or a program that fills
# the others cannot take it. The names in $LOGDIR are links to it.
GUARD=$R/tmp/oqvr/guard
mkdir -p "$GUARD" 2>/dev/null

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
	''|*[!0-9]*) UP=999999999 ;;
	*) UP_OK=1 ;;
	esac
}

# NUM = $1 as a decimal integer if it is 1..9 digits (an uptime passes 6 after 11 days) once leading zeros are dropped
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
	[ ${#NUM} -le 9 ] || { NUM=; return 1; }
}

hold_forever() { while :; do sleep 3600; done; }

# --- Front status LED ------------------------------------------------------
# Shows state to someone watching the headset when there is no USB link:
#   red solid         stage 1 running (the init), waiting for a UDC
#   green solid       gadget bound to a UDC, waiting for the host to configure it
#   green heartbeat   host configured the gadget: telnet ready
#   white solid       telnetd and an SSH server (dropbear or sshd) both run: ready, with or without the cable
#   red fast blink    the return to Android is under way (the return's lock, /tmp/oqvr/boot-warm.lock)
#   green fast blink  the power key is held inside its return window: releasing it now returns to Android
#                     (/tmp/oqvr/led-cue, written by oqvr-sleepd; the same LED attributes as every other stage)
#   blue slow blink   asleep (the power key's soft sleep; red and green off; 0.5 s every 3 s): only when the sleep
#                     hook asks for it (/tmp/oqvr/led-sleep reads `asleep`; oqvr-sleep writes it unless OQVR_SLEEP_LED=0);
#                     the reset and the return cue win over it, it wins over white
#   blue heartbeat    kernel default trigger (DT): kernel alive. Touched only for white (blue solid);
#                     leaving white puts back the trigger blue had before
# Callers only write the wanted stage to /tmp (led_stage); led_worker, a separate process, applies it, so a failing or
# stuck LED write can never delay the init or the return. Once a return is under way its colour wins over everything; otherwise white wins over /tmp/oqvr/led-state while both servers run, and the sleep colour over white. The worker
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
		[ -d "$R/tmp/oqvr/boot-warm.lock" ] && st=reset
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

# The screen while no program has the display: a few words, drawn once in front of each eye, instead of the kernel log.
# Drawing the log took 4 to 20 ms a line in the program that printed it, with that CPU's interrupts off; whoever printed
# next had to go on with the lines still waiting, the service manager too. So the kernel's messages go to console
# SCR_LOG, which is never shown. The log itself, its pstore copy and its levels stay as they are. A panic is still drawn
# on the screen (the kernel sees to it).
# What it shows (SCR_M):
#   boot     each finished stage with its time, a failed one in red with its reason; one that says it takes long (busy),
#            with what it does. After SCR_STALL s without a new one on a boot that runs on its own, and none busy: that,
#            and the kernel's last errors
#   install  the programs are being installed (oqvr-packages): that, and how many are in place
#   still    a program has the display or is about to: a picture that stays as it is, seen whenever one hands over to
#            the next
#   ended    the last program ended and none has followed for SCR_GONE looks, not asleep: its end in words, the way back
#   return   the return to Android, with its reason
#   pin      the PIN of a start without the app (oqvr-state), whose lines are in /tmp/oqvr/pin
# Stage 1 sets it up (screen_setup); stage 2 goes on only where that worked (/tmp/oqvr/screen). Where it did not, the
# kernel log is drawn as before.
SCR_LOG=8
SCR_ROTATE=3
SCR_FB_WAIT=2
SCR_STALL=10
SCR_GONE=3
# The part of the console the lenses show, in characters of 16 x 32 pixels: SCR_W wide around each eye's centre, the rows
# SCR_TOP to SCR_END of 60. The centres are a quarter of the console less one column from the middle (896 pixels): on the
# headset 883, 959 or 1035 by the lenses' position, and text drawn wider apart than the eyes look cannot be fused.
SCR_W=50
SCR_TOP=17
SCR_LIST=19
SCR_END=44
SCR_COLS=229

# scr_row ROW COLOUR TEXT: one row in front of both eyes, blank to its end (COLOUR: the terminal's number).
scr_row() {
	printf "\033[0;$2m\033[$1;${SCR_L}H%-$SCR_W.${SCR_W}s\033[$1;${SCR_RT}H%-$SCR_W.${SCR_W}s" "$3" "$3" 2>/dev/null >&5
}
# scr_mid ROW COLOUR TEXT: the same, TEXT in the middle.
scr_mid() {
	scr_p=$(((SCR_W - ${#3}) / 2))
	[ "$scr_p" -gt 0 ] || scr_p=0
	scr_row "$1" "$2" "$(printf "%${scr_p}s%s" '' "$3")"
}
# scr_text ROW COLOUR TEXT: TEXT on ROW and the next, printable ASCII only.
scr_text() {
	scr_t=$(printf '%s' "$3" | tr -c ' -~' '?')
	scr_row "$1" "$2" "$scr_t"
	scr_row $(($1 + 1)) "$2" "$(printf '%s' "$scr_t" | cut -c $((SCR_W + 1))-)"
}
scr_clear() { printf '\033[0m\033[2J\033[?25l' 2>/dev/null >&5; }
scr_open() {
	scr_d=$R/dev/tty1
	[ -c "$scr_d" ] || { [ -n "$R" ] && [ -f "$scr_d" ]; } || return 1
	command exec 5>> "$scr_d" || return 1
	SCR_L=$((SCR_COLS / 4 + 2 - SCR_W / 2))
	SCR_RT=$((SCR_COLS - SCR_COLS / 4 - SCR_W / 2))
} 2>/dev/null

# Stage 1's part, before the display comes up: the kernel's messages to the hidden console, then the console upright as
# soon as there is a framebuffer. 1: not possible, with the messages on the screen again.
screen_setup() {
	scr_open || return 1
	# writes: a virtual console made, the kernel's messages sent to it (the VT layer's state)
	{ : > "$R/dev/tty$SCR_LOG" && setlogcons "$SCR_LOG"; } 2>/dev/null || return 1
	scr_f=$R/sys/class/graphics/fbcon/rotate
	scr_n=0
	while :; do
		# writes: the text console's rotation (without a framebuffer the kernel ignores it)
		echo "$SCR_ROTATE" 2>/dev/null > "$scr_f"
		scr_r=
		read -r scr_r 2>/dev/null < "$scr_f"
		[ "$scr_r" = "$SCR_ROTATE" ] && break
		# Once the display's stage is over, SCR_FB_WAIT s more
		if [ -e "$R/tmp/oqvr/boot-bringup/display.status" ]; then
			scr_n=$((scr_n + 1))
			if [ "$scr_n" -gt $((SCR_FB_WAIT * 10)) ]; then
				# writes: the kernel's messages on the screen again
				setlogcons 0 2>/dev/null
				log "no upright text console: the screen shows the kernel log"
				return 1
			fi
		fi
		sleep 0.1
	done
	: > "$R/tmp/oqvr/screen"
}

scr_alive() { scr_p=; read -r scr_p 2>/dev/null < "$1"; case $scr_p in '' | *[!0-9]*) return 1 ;; esac; kill -0 "$scr_p" 2>/dev/null; }
# What to show now -> SCR_M, SCR_WHY.
scr_look() {
	scr_c=$R/tmp/oqvr/client
	if [ -d "$R/tmp/oqvr/boot-warm.lock" ] || [ -e "$R/tmp/oqvr/boot-return" ]; then
		SCR_M=return SCR_WHY=
		read -r SCR_WHY 2>/dev/null < "$R/tmp/oqvr/boot-warm" || read -r SCR_WHY 2>/dev/null < "$R/tmp/oqvr/boot-return"
	elif [ -e "$R/tmp/oqvr/pin" ]; then
		SCR_M=pin
	elif scr_alive "$scr_c/pid" || scr_alive "$scr_c/sup"; then
		SCR_M=still scr_g=0
	elif [ ! -e "$R/tmp/oqvr/sleep/asleep" ] && scr_alive "$R/run/oqvr-packages/progress"; then
		SCR_M=install
	elif [ ! -e "$scr_c/state" ]; then
		SCR_M=boot
	elif [ "$SCR_M" = install ]; then
		# the lobby follows
		SCR_M=still scr_g=0
	elif [ -e "$R/tmp/oqvr/sleep/asleep" ]; then
		scr_g=0
	else
		scr_g=$((scr_g + 1))
		[ "$scr_g" -lt "$SCR_GONE" ] && return 0
		SCR_M=ended
		read -r SCR_WHY 2>/dev/null < "$scr_c/state"
	fi
}
# The list from its start (a new page when it is full).
scr_page() {
	scr_clear
	scr_row "$SCR_TOP" 1 "OQVR: starting Linux"
	scr_y=$SCR_LIST
}
# The stage lines that are new since the last call (file 4), one short row each; a skipped stage is no news.
scr_stages() {
	while read -r scr_w scr_name scr_st scr_d <&4; do
		[ "$scr_w" = stage ] || continue
		scr_at=$UP
		scr_last=$scr_name
		[ -z "$scr_told" ] || { scr_told=; for scr_i in 0 1 2 3; do scr_row $((SCR_END - scr_i)) 0 ''; done; }
		[ "$scr_name" = bringup ] && scr_done=1
		[ "$scr_name" != "$scr_busy" ] || scr_busy=
		case $scr_st in ok | bound | configured | done | FAIL) ;; busy) scr_busy=$scr_name ;; *) continue ;; esac
		[ "$scr_y" -le $((SCR_END - 7)) ] || scr_page
		scr_s=${scr_d##*t=}
		if [ "$scr_st" = FAIL ]; then
			scr_row "$scr_y" "1;31" "$(printf '%7s  %-12s failed' "$scr_s" "$scr_name")"
			scr_text $((scr_y + 1)) 31 "${scr_d% t=*}"
			scr_y=$((scr_y + 3))
		elif [ "$scr_st" = busy ]; then
			scr_text "$scr_y" 1 "${scr_d% t=*}"
			scr_y=$((scr_y + 2))
		else
			scr_row "$scr_y" 0 "$(printf '%7s  %s' "$scr_s" "$scr_name")"
			scr_y=$((scr_y + 1))
		fi
	done
}
# Nothing new for SCR_STALL s while a boot of its own is not done: said once, with the kernel's last errors.
scr_stall() {
	[ -z "$scr_told$scr_done$scr_busy" ] && [ $((UP - scr_at)) -ge "$SCR_STALL" ] || return 0
	scr_b=
	read -r scr_b 2>/dev/null < "$R/tmp/oqvr/boot-mode"
	[ "$scr_b" = autonomous ] || return 0
	scr_told=1
	scr_row $((SCR_END - 3)) 33 "Still waiting after: ${scr_last:-the start}"
	scr_i=2
	dmesg -r 2>/dev/null | grep '^<[0-3]>' | tail -n 3 | sed 's/^<[0-9]*>\(\[[^]]*\] *\)\{0,1\}//' | tr -c ' -~\n' '?' |
		while IFS= read -r scr_e; do
			scr_row $((SCR_END - scr_i)) 31 "$scr_e"
			scr_i=$((scr_i - 1))
		done
}
# How many programs are in place: the second line of a file in RAM, drawn when it has changed.
scr_count() {
	scr_i=
	{ read -r scr_i && read -r scr_i; } 2>/dev/null < "$R/run/oqvr-packages/progress" || return 0
	[ "$scr_i" != "$scr_n" ] || return 0
	scr_n=$scr_i
	scr_mid 31 0 "$scr_i"
}
# The four lines of the PIN's screen: a title, a line, what is typed; drawn when they changed.
scr_pin() {
	scr_i=$(cat "$R/tmp/oqvr/pin" 2>/dev/null)
	[ "$scr_i" != "$scr_n" ] || return 0
	scr_n=$scr_i
	scr_y=26
	printf '%s\n' "$scr_i" | while IFS= read -r scr_e; do
		case $scr_y in 26) scr_mid 26 1 "$scr_e" ;; *) scr_mid "$scr_y" 0 "$scr_e" ;; esac
		scr_y=$((scr_y + 2))
	done
	# A line that is not there any more
	for scr_y in 28 30 32; do
		[ "$(printf '%s\n' "$scr_i" | wc -l)" -gt $(((scr_y - 26) / 2)) ] || scr_mid "$scr_y" 0 ''
	done
}
screen_worker() {
	trap '' HUP INT
	[ -e "$R/tmp/oqvr/screen" ] && scr_open || return 0
	SCR_M=boot SCR_WHY= scr_was= scr_g=0 scr_told= scr_done= scr_busy= scr_last= scr_in=
	uptime_s
	scr_at=$UP
	while :; do
		uptime_s
		scr_look
		if [ "$SCR_M" != "$scr_was" ]; then
			scr_was=$SCR_M
			scr_clear
			case $SCR_M in
			boot) scr_page; scr_in= ;;
			install) scr_mid 29 1 "Installing programs"; scr_n= ;;
			pin) scr_n= ;;
			still)
				scr_mid 29 1 "OQVR"
				scr_mid 31 0 "One moment"
				;;
			ended)
				scr_mid 26 1 "No program is running"
				scr_text 28 0 "The last one: ${SCR_WHY:-no reason known}"
				scr_row 31 0 "Back to Android: hold the power key for 3 to 6 s"
				scr_row 32 0 "and let go when the LED blinks green fast."
				;;
			return)
				scr_mid 28 1 "Returning to Android"
				scr_text 30 0 "$SCR_WHY"
				;;
			esac
		fi
		if [ "$SCR_M" = boot ]; then
			[ -n "$scr_in" ] || { [ -e "$LOGDIR/stages" ] && exec 4< "$LOGDIR/stages" && scr_in=1; }
			[ -z "$scr_in" ] || scr_stages
			scr_stall
			sleep 0.2
		elif [ "$SCR_M" = install ]; then
			scr_count
			sleep 0.2
		elif [ "$SCR_M" = pin ]; then
			scr_pin
			sleep 0.1
		else
			sleep 2
		fi
	done
}

# Follow the kernel log into /tmp/kernel.log. BusyBox dmesg can't follow and cat exits on EPIPE (reader overrun), so
# restart cat and drop records already written (by sequence number). Dictionary continuation lines (leading space) are
# skipped. Bounded: past KLOG_MAX bytes the file becomes /tmp/kernel.log.1 (the one before is dropped) and a new one
# starts (KLOG_MAX 0: one file, never rotated). It also counts the kernel-log lines the monitor acts on, since boot,
# into /tmp/oqvr/log/klog.count ("oops=N trip=N lcdbf=N geni=N lcdbr=N", then the host's classes and `seq=N`, the last
# record counted; replaced whole on every change). The classes and their patterns are /etc/klog-patterns (KLOG_PATTERNS), the one set the host tools judge by as well; what each class
# means is there. Without that file (or with a class missing from it) the follower writes no counts: the monitor then
# says its kernel-log rules are blind. Only the kernel's own records count (facility 0): whatever a program writes to
# /dev/kmsg carries another facility, which the kernel sees to, and may quote any text.
# A follower started anew (stage 2's, after stage 1's, or after a fault) goes on from the last one's counts and counts only
# the records after its `seq`: a count never falls, although the kernel's ring no longer holds the boot's first lines by
# then. Without a usable count file it counts the whole ring. It writes the log on where the last one ended (its last
# sequence number, /tmp/oqvr/log/klog.seq). Every KLOG_BEAT s it writes a new number to
# /tmp/oqvr/log/klog.beat, from the program that counts: the monitor reads it, and says so when it stands still. When that
# program ends, so does this function, a quiet kernel log or not.
# The three files are in $GUARD, linked from the log directory. New counts replace the old ones only once they read back
# whole: a full disk leaves the last good counts, and the next beat tries again.
KLOG_PATTERNS=$R/etc/klog-patterns
KLOG_BEAT=5
klog() {
	# A host-driven boot keeps the whole log in one file: the host's reads count kernel-log lines since boot in it.
	grep -q 'oqvr_boot_deadman=' "$R/proc/cmdline" 2>/dev/null && KLOG_MAX=0
	for k_f in klog.count klog.seq klog.beat; do
		[ -L "$LOGDIR/$k_f" ] || ln -sf "../guard/$k_f" "$LOGDIR/$k_f" 2>/dev/null
	done
	k_seq=
	read -r k_seq 2>/dev/null < "$GUARD/klog.seq"
	k_size=$(wc -c 2>/dev/null < "$R/tmp/kernel.log")
	{
		# A write to a reader that is gone is this side's end (the empty line is the beat), never a silent loop.
		trap '' PIPE
		while :; do cat "$R/dev/kmsg"; sleep 1; done 2>/dev/null &
		while echo 2>/dev/null; do sleep "$KLOG_BEAT"; done
		kill "$!"
	} | awk -v out="$R/tmp/kernel.log" -v max="$KLOG_MAX" -v bytes="${k_size:-0}" -v had="${k_seq:--1}" \
		-v sf="$GUARD/klog.seq" -v bf="$GUARD/klog.beat" -v cnt="$GUARD/klog.count" -v pf="$KLOG_PATTERNS" -v q="'" '
		function dump() {
			if (!ok) return
			t = ""
			for (i = 1; i <= np; i++) t = t pn[i] "=" (c[pn[i]] + 0) " "
			t = t "seq=" cseq
			print t > (cnt ".new")
			close(cnt ".new")
			# BusyBox awk reports no failed write
			l = ""
			getline l < (cnt ".new")
			close(cnt ".new")
			due = (l != t || system("mv -f " q cnt ".new" q " " q cnt q) != 0)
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
			# The counts so far: all of the classes, or none of them.
			cseq = -1
			n = 0
			if ((getline l < cnt) > 0) {
				split(l, w, " ")
				for (i in w) {
					if (w[i] !~ /^[a-z]+=[0-9]+$/) continue
					split(w[i], kv, "=")
					if (kv[1] == "seq") cseq = kv[2] + 0
					else if (have[kv[1]]) { c[kv[1]] = kv[2] + 0; n++ }
				}
			}
			close(cnt)
			if (cseq < 0 || n != np) { cseq = -1; split("", c) }
			dump()
		}
		/^$/ { if (due) dump(); print ++beat > bf; close(bf); next }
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
			if (seq > had + 0) {
				line = sprintf("[%12.6f] %s", f[3] / 1000000, msg)
				print line >> out
				fflush(out)
				print seq > sf
				close(sf)
				bytes += length(line) + 1
				if (max > 0 && bytes > max) {
					close(out)
					system("mv -f " q out q " " q out ".1" q)
					bytes = 0
				}
			}
			# The first field is facility * 8 + level; 0 to 7 is the kernel itself.
			if (!ok || f[1] + 0 >= 8 || seq <= cseq) next
			lc = tolower(msg)
			hit = 0
			for (i = 1; i <= np; i++)
				if ((pci[i] ? lc : msg) ~ pre[i]) { c[pn[i]]++; hit = 1 }
			if (hit) { cseq = seq; dump() }
		}'
}

# --- The monitor ----------------------------------------------------------------------------------------
# One process, reads only, every MON_PERIOD s. It grew out of the battery guard: a headset running on its own has
# no host watching it, so the few checks that protect the hardware, or keep the way back to Android open, run
# here. Each rule below says why it exists; a rule that only logs never stops anything. The actions:
#   stop the client  stage 2: `oqvr-client stop REASON`: one SIGTERM to the streaming client, never SIGKILL; the
#                    client is not started again until the user asks (a press of the power key, or oqvr-client
#                    start). Stage 1 runs no client: nothing to stop.
#   return           the warm return to Android (the stage's own return program), after the client stop and at most MON_STOP_WAIT s
#                    of waiting for it, with the reason and the last MON_KEEP samples in pmsg and the kernel log.
#   hold             host mode only (MON_HOLD=1: oqvr_boot_deadman= on the command line), for the Oops rule and the
#                    hard-zone rule: stop the client and log, no return. The developer's PC is watching this boot,
#                    keeps reading the headset and returns it itself. Only while the host's heartbeat is fresh
#                    (MON_HB_FRESH): once it is older, or there has been none, the rule returns as on its own.
#                    Every other return rule acts in both modes.
# Reads, the log files and the shells stay available whatever a rule did; nothing here waits for a key press.
# Its own process, so a sysfs read that hangs can never hold up the return request or the dead-man. Under systemd a
# pass that does not finish within the unit's WatchdogSec is the unit's failure, and its OnFailure= is the return.
#
# The block between the BEGIN/END markers reads sensors and judges them; it needs R, UP, log, to_num and the
# action hooks mon_client_alive, mon_act_stop and mon_act_return (the sourcing program's), and is tested on
# its own.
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
# supply whose type reads Battery (a fuel gauge registered under its chip name); empty if none. A supply whose scope
# reads Device is the battery of a connected device (a gamepad's), never the headset's: with the gauge gone it must
# not be judged in the gauge's place.
guard_find() {
	GUARD_PS=
	if [ -e "$R/sys/class/power_supply/battery/capacity" ]; then
		GUARD_PS=$R/sys/class/power_supply/battery
		return
	fi
	for gp in "$R"/sys/class/power_supply/*; do
		gy=
		read -r gy 2>/dev/null < "$gp/type"
		[ "$gy" = Battery ] || continue
		gy=
		read -r gy 2>/dev/null < "$gp/scope"
		[ "$gy" = Device ] && continue
		GUARD_PS=$gp
		return
	done
}

# The SoC's on-die sensors besides CPU and GPU (tsens): stock throttles them from 95-100 C, so they share the CPU's
# levels; any zone not named here is a board sensor.
ZONE_DIE="aoss0-thermal aoss1-thermal wlan-thermal video-thermal mem-thermal q6-hvx-thermal camera-thermal compute-thermal npu-thermal"
# MZC = the class of zone type $1: gpu (the GPU's own sensors), cpu (cores, clusters), die (the SoC's other
# on-die sensors, ZONE_DIE), battery (the fuel gauge's zone: judged by the battery rules, which read the same
# sensor), fan (the kernel's fan zone: the highest 5 s mean of the other sensors, which drives the fan; recorded in
# the sample, never judged, since the sensors it averages are judged themselves), mean (the kernel's zones for the CPU
# and GPU clock limits, of the same kind) or other (a board sensor).
# fan and mean are derived: with a sensor dead they report a fixed fail-safe value, so that the kernel's limits apply, and
# never an error. So they are no measurement: never judged, never the hottest, and never a sign that a sensor is alive.
mon_zclass() {
	case $1 in
	cpu-gold-thermal|cpu-prime-thermal|gpu-max-thermal) MZC=mean ;;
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
	MB_MV=
	MB_TEMP=
	MB_CUR=
	MB_ST=
	if [ -n "$MB_PS" ]; then
		# Over 100 % is no percentage, and -273.1 C is the gauge's register at 0: both count as unreadable.
		guard_val "$MB_PS/capacity" && [ "$GV" -le 100 ] && MB_CAP=$GV
		guard_val "$MB_PS/temp" && [ "$GV" -gt -2731 ] && MB_TEMP=$GV
		mr=
		read -r mr _ 2>/dev/null < "$MB_PS/voltage_now"
		mon_int "$mr" && [ "$MI" -gt 0 ] && MB_MV=$((MI / 1000))
		mr=
		read -r mr _ 2>/dev/null < "$MB_PS/current_now"
		mon_int "$mr" && MB_CUR=$MI
		read -r MB_ST _ 2>/dev/null < "$MB_PS/status"
	fi
	# Thermal zones: the hottest one and those at the return (MZ_RET, also in MZ_HARD), hard (MZ_HARD) and stop
	# (MZ_STOP) level of their class, each as TYPE:VALUE>=LEVEL (milli-C). A zone that was at its hard level at its
	# last reading and has none now stays in MZ_HARD with that reading: a sensor that goes away has not cooled down.
	# MZ_N = the on-die sensors read: a board sensor or a derived zone says nothing about the die's heat.
	MZ_N=0
	mz_was=$MZ_HARDW
	MZ_HARDW=
	mz_seen=
	mz_there=
	MZ_FAN=
	MZ_MEAN=
	MZ_HOT=
	MZ_HOTV=
	MZ_HARD=
	MZ_HARDV=
	MZ_RET=
	MZ_STOP=
	for mz in "$R"/sys/class/thermal/thermal_zone*; do
		[ -d "$mz" ] || continue
		mzt=
		read -r mzt _ 2>/dev/null < "$mz/type"
		mzt=${mzt:-${mz##*/}}
		mz_there="$mz_there $mzt"
		mt=
		read -r mt _ 2>/dev/null < "$mz/temp" || continue
		mon_int "$mt" || continue
		mzv=$MI
		mz_seen="$mz_seen $mzt"
		mon_zclass "$mzt"
		[ "$MZC" = battery ] && continue
		if [ "$MZC" = fan ]; then MZ_FAN=$mzv; continue; fi
		if [ "$MZC" = mean ]; then MZ_MEAN="$MZ_MEAN,${mzt%-thermal}:$mzv"; continue; fi
		if [ -z "$MZ_HOTV" ] || [ "$mzv" -gt "$MZ_HOTV" ]; then MZ_HOT=$mzt; MZ_HOTV=$mzv; fi
		case $MZC in
		cpu|gpu|die)
			MZ_N=$((MZ_N + 1))
			mh=$ZONE_HARD_CPU
			ms=$ZONE_STOP_CPU
			[ "$mzv" -lt "$ZONE_RET_CPU" ] || MZ_RET="$MZ_RET $mzt:$mzv>=$ZONE_RET_CPU"
			;;
		*) mh=$ZONE_HARD_OTHER; ms=$ZONE_STOP_OTHER ;;
		esac
		if [ "$mzv" -ge "$mh" ]; then
			MZ_HARD="$MZ_HARD $mzt:$mzv>=$mh"
			MZ_HARDW="$MZ_HARDW $mzt:$mzv>=$mh"
			if [ -z "$MZ_HARDV" ] || [ "$mzv" -gt "$MZ_HARDV" ]; then MZ_HARDV=$mzv; fi
		elif [ "$mzv" -ge "$ms" ]; then
			MZ_STOP="$MZ_STOP $mzt:$mzv>=$ms"
		fi
	done
	for mzw in $mz_was; do
		case "$mz_seen " in *" ${mzw%%:*} "*) continue ;; esac
		MZ_HARD="$MZ_HARD ${mzw%%:*}:unreadable,last:${mzw#*:}"
		MZ_HARDW="$MZ_HARDW $mzw"
		mzv=${mzw#*:}
		mzv=${mzv%%>*}
		if [ "${mzw##*=}" = "$ZONE_HARD_CPU" ] && [ "$mzv" -ge "$ZONE_RET_CPU" ]; then
			MZ_RET="$MZ_RET ${mzw%%:*}:unreadable,last:$mzv>=$ZONE_RET_CPU"
		fi
		if [ -z "$MZ_HARDV" ] || [ "$mzv" -gt "$MZ_HARDV" ]; then MZ_HARDV=$mzv; fi
	done
	MZ_HARD=${MZ_HARD# }
	MZ_RET=${MZ_RET# }
	MZ_STOP=${MZ_STOP# }
	MZ_MEAN=${MZ_MEAN#,}
	# MZ_ALL = every zone there was since the bring-up, MZ_GONE = those of them with no reading now: gone, or there
	# and unreadable (their names, once each).
	for mzw in $mz_there; do
		case " $MZ_ALL " in *" $mzw "*) ;; *) MZ_ALL="$MZ_ALL $mzw" ;; esac
	done
	MZ_ALL=${MZ_ALL# }
	MZ_GONE=
	for mzw in $MZ_ALL; do
		case "$mz_seen " in *" $mzw "*) ;; *) MZ_GONE="$MZ_GONE $mzw" ;; esac
	done
	MZ_GONE=${MZ_GONE# }
	# The fan (hwmon pwmfan): rpm and pwm.
	MF_RPM=
	MF_PWM=
	MF_RAW="no pwmfan hwmon"
	for mh in "$R"/sys/class/hwmon/hwmon*; do
		mn=
		read -r mn _ 2>/dev/null < "$mh/name"
		[ "$mn" = pwmfan ] || continue
		mr=
		read -r mr _ 2>/dev/null < "$mh/fan1_input"
		mon_int "$mr" && MF_RPM=$MI
		MF_RAW="fan1_input '$mr'"
		mr=
		read -r mr _ 2>/dev/null < "$mh/pwm1"
		mon_int "$mr" && MF_PWM=$MI
		MF_RAW="$MF_RAW, pwm1 '$mr'"
		break
	done
	# The charger's keepalive status (the charger driver's own guard): mode, charge state (0..4 = charging),
	# temperature (0.1 C) and voltage (uV) as the driver last saw them, whether and when it last fed the watchdog (its
	# passes end with that), the guard's state and its reason.
	MC_MODE=
	MC_STATE=
	MC_T=
	MC_V=
	MC_INPUT=
	MC_PET=
	MC_PETS=
	MC_ST=
	MC_WHY=
	MC_EN=
	for mk in "$R"/sys/bus/spmi/drivers/quest2-charger-status/*/charger_keepalive; do
		[ -r "$mk" ] || continue
		while read -r mck mcv mcr; do
			case $mck in
			mode) MC_MODE=$mcv ;;
			charge_state) mon_int "$mcv" && MC_STATE=$MI ;;
			temp_0.1C) mon_int "$mcv" && MC_T=$MI ;;
			voltage_uV) mon_int "$mcv" && MC_V=$MI ;;
			input) MC_INPUT=$mcv ;;
			petting) MC_PET=$mcv ;;
			last_pet_ms)
				# In seconds: mon_int takes 9 digits, and there are more ms than that after 11 days.
				case $mcv in
				????*) mon_int "${mcv%???}" && MC_PETS=$MI ;;
				?*) MC_PETS=0 ;;
				esac
				;;
			state) MC_ST=$mcv ;;
			enabled) MC_EN=$mcv ;;
			stop_reason) MC_WHY="$mcv${mcr:+ $mcr}" ;;
			esac
		done 2>/dev/null < "$mk"
		break
	done
	# The kernel-log counters (klog).
	# The highest each has been since this program started: counts that are lost later still hold. MK_OK: this pass read
	# all five; a line cut short or an empty file is no reading, never zeros.
	MK_OK=
	MK_BEAT=
	read -r MK_BEAT _ 2>/dev/null < "$R/tmp/oqvr/log/klog.beat"
	mkl=
	if read -r mkl 2>/dev/null < "$R/tmp/oqvr/log/klog.count"; then
		mkn=0
		for mkw in $mkl; do
			mon_int "${mkw#*=}" || continue
			case $mkw in
			oops=*) mkn=$((mkn + 1)); [ "$MI" -le "$MK_OOPS" ] || MK_OOPS=$MI ;;
			trip=*) mkn=$((mkn + 1)); [ "$MI" -le "$MK_TRIP" ] || MK_TRIP=$MI ;;
			lcdbf=*) mkn=$((mkn + 1)); [ "$MI" -le "$MK_LCDBF" ] || MK_LCDBF=$MI ;;
			geni=*) mkn=$((mkn + 1)); [ "$MI" -le "$MK_GENI" ] || MK_GENI=$MI ;;
			lcdbr=*) mkn=$((mkn + 1)); [ "$MI" -le "$MK_LCDBR" ] || MK_LCDBR=$MI ;;
			esac
		done
		[ "$mkn" = 5 ] && MK_OK=1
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

# mon_demo: a demonstration of a battery stop without heating or draining the pack. The file /tmp/oqvr/monitor/demo
# (RAM, gone with the boot) holds one line, `temp N` (0.1 C) or `capacity N` (%), judged in place of the gauge's
# reading only while that one reads better: it can bring a stop or the return forward, never hold one off, and an
# unreadable gauge stays unreadable. For MON_DEMO_PASSES passes; then the file is removed. Every action it causes says
# so (MB_DEMO).
mon_demo() {
	MB_DEMO=
	[ -e "$R/tmp/oqvr/monitor/demo" ] || { MS_DEMO=0; return 0; }
	MS_DEMO=$((MS_DEMO + 1))
	dk= dv=
	read -r dk dv 2>/dev/null < "$R/tmp/oqvr/monitor/demo"
	if [ "$MS_DEMO" -gt "$MON_DEMO_PASSES" ]; then
		rm -f "$R/tmp/oqvr/monitor/demo"
		MS_DEMO=0
		log "monitor: DEMO ended after $MON_DEMO_PASSES passes; the gauge's own readings again"
		return 0
	fi
	to_num "$dv" || { log "monitor: DEMO: not a value: '$dk $dv'; ignored"; return 0; }
	case $dk in
	temp)
		[ -n "$MB_TEMP" ] && [ "$NUM" -gt "$MB_TEMP" ] || return 0
		MB_DEMO=" (DEMO reading; the gauge reads $MB_TEMP)"
		MB_TEMP=$NUM
		;;
	capacity)
		[ -n "$MB_CAP" ] && [ "$NUM" -lt "$MB_CAP" ] || return 0
		MB_DEMO=" (DEMO reading; the gauge reads $MB_CAP %)"
		MB_CAP=$NUM
		;;
	*) log "monitor: DEMO: unknown '$dk'; ignored"; return 0 ;;
	esac
	log "monitor: DEMO $dk $NUM, pass $MS_DEMO of $MON_DEMO_PASSES$MB_DEMO"
}

# mon_init: the rule state.
mon_init() {
	MON_T0=$UP
	MB_TLAST=$UP
	MB_TPREV=
	MB_DEMO=
	MS_DEMO=0
	MZ_LAST=$UP
	MZ_HARDW=
	MZ_ALL=
	MS_BHOT=0
	MS_BLOW=0
	MS_BVLOW=0
	MS_LOWNO=0
	MS_LOWHOLD=
	MS_ZHARD=0
	MS_ZRET=0
	MS_CHG=0
	MS_CHGNONE=0
	MS_PAUSE=
	MS_FAN=0
	MS_FBLIND=0
	MS_TBLIND=0
	MS_ZBLIND=0
	MS_KBEAT=
	MS_KSAME=0
	MON_AWAKE=1
	MS_ZSTATE=idle
	MS_ZSTOP_AT=
	MS_ZREF=
	MS_NOTE=
	MS_GENI=0
	MK_OOPS=0
	MK_TRIP=0
	MK_LCDBF=0
	MK_GENI=0
	MK_LCDBR=0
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

# MB_DETAIL = the gauge's voltage, current, learned and design capacity, cycles and health, for the low-capacity
# lines: a worn pack under load can read a low capacity while Android's own gauge still shows much more, and these
# tell the two apart. Reads only; a missing attribute is left out.
mon_gauge_detail() {
	MB_DETAIL=
	for ga in voltage_now current_now charge_full charge_full_design cycle_count health; do
		gd=
		read -r gd _ 2>/dev/null < "$MB_PS/$ga" || continue
		[ -n "$gd" ] && MB_DETAIL="$MB_DETAIL $ga=$gd"
	done
	MB_DETAIL=${MB_DETAIL# }
}

# mon_low_hold: with oqvr_charge_low=on on the command line (MON_LOWCHG=1), a capacity under BAT_RET_CAP % does not return
# while the battery charges: the client stops and stays stopped, so that the charger's current goes into the battery, until
# BAT_WARN_CAP %. 0 = it holds. Charging means what the charger itself reports in a sample not older than CHG_STALE s; on
# BAT_READS passes in a row without it the return follows, and at once where it never charged. A capacity that cannot be
# read is never held, and the voltage floor and every other rule stay as they are: this can delay the percentage floor
# only, never the cell's own. Above BAT_RET_CAP % the hold ends with the charging too: nothing calls for it then.
mon_low_hold() {
	[ "$MON_LOWCHG" = 1 ] || return 1
	if [ -n "$MB_CAP" ] && [ -n "$MB_MV" ] && [ "$MB_MV" -ge "$BAT_RET_MV" ] && [ "$MC_MODE:$MC_ST:$MC_INPUT:$MC_EN:$MC_PET" = keepalive:charging:yes:yes:yes ] &&
	   [ -n "$MC_STATE" ] && [ "$MC_STATE" -ge 1 ] && [ "$MC_STATE" -le 4 ] &&
	   [ -n "$MC_PETS" ] && [ $((UP - MC_PETS)) -le "$CHG_STALE" ]; then
		MS_LOWNO=0
		[ "$MS_BLOW" -ge "$BAT_READS" ] && MS_LOWHOLD=1
	else
		MS_LOWNO=$((MS_LOWNO + 1))
	fi
	if [ -n "$MS_LOWHOLD" ] && { [ -z "$MB_CAP" ] || [ "$MB_CAP" -ge "$BAT_WARN_CAP" ] || [ "$MS_LOWNO" -ge "$BAT_READS" ]; }; then
		MS_LOWHOLD=
		mon_clear lowhold "the hold for charging ends: capacity ${MB_CAP:-unreadable} %, $MS_LOWNO reads without charging"
	fi
	[ -n "$MS_LOWHOLD" ] || return 1
	mon_note lowhold "battery capacity $MB_CAP % < $BAT_RET_CAP % and charging: the client stops until $BAT_WARN_CAP %; no return above $BAT_RET_MV mV"
	[ "$MCL" = running ] && MON_STOP=${MON_STOP:-"battery low ($MB_CAP %), charging to $BAT_WARN_CAP % first"}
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
		[ "$MS_BAT" = "$MB_PS" ] || log "monitor: battery ${MB_PS##*/}: warn at $BAT_WARN_TEMP, stop the client at $BAT_STOP_TEMP, return after $BAT_READS reads above $BAT_RET_TEMP (0.1 C), below $BAT_RET_CAP % or below $BAT_RET_MV mV"
		MS_BAT=$MB_PS
	fi
	mb_src="gauge ${MB_PS##*/}"
	[ -n "$MB_PS" ] || mb_src="no battery supply"
	if [ -n "$MB_TEMP" ]; then
		MB_TLAST=$UP
		MS_TBLIND=0
		MB_TPREV=$MB_TEMP
		mon_clear gaugetemp "battery temp readable again: $MB_TEMP (0.1 C)"
	fi
	if [ -z "$MB_TEMP" ] && [ "$MS_BHOT" -gt 0 ]; then
		# Unreadable right after a read above the limit: it cannot be shown to have cooled, so it counts as one more.
		MS_BHOT=$((MS_BHOT + 1))
		log "monitor: battery temp unreadable, last $MB_TPREV > $BAT_RET_TEMP (0.1 C) ($mb_src) (read $MS_BHOT of $BAT_READS)"
		[ "$MS_BHOT" -ge "$BAT_READS" ] && MON_RET="battery temp unreadable, last $MB_TPREV > $BAT_RET_TEMP (0.1 C), on $BAT_READS reads in a row ($mb_src)"
	elif [ -n "$MB_TEMP" ] && [ "$MB_TEMP" -gt "$BAT_RET_TEMP" ]; then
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
	elif [ -z "$MB_TEMP" ] && [ "$MCL" = running ]; then
		# Unreadable since the stop level: the stop holds.
		case " $MS_NOTE " in *" batstop "*) MON_STOP="battery temp unreadable, last $MB_TPREV (0.1 C), stopped at $BAT_STOP_TEMP ($mb_src)" ;; esac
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
	# The low-battery stop: capacity under BAT_RET_CAP % or voltage under BAT_RET_MV mV, each on BAT_READS reads in
	# a row; the cell charges in Android only. A capacity or voltage that cannot be read counts as a read under its
	# limit: the floor cannot be shown to hold, so an unreadable gauge returns after BAT_READS reads, never later than
	# a low one. Every line carries both values, both limits and the gauge it read.
	mb_c=unreadable
	mb_v=unreadable
	[ -n "$MB_CAP" ] && mb_c="$MB_CAP %"
	[ -n "$MB_MV" ] && mb_v="$MB_MV mV"
	mb_now="capacity $mb_c, voltage $mb_v (limits $BAT_RET_CAP %, $BAT_RET_MV mV; $mb_src)"
	# The percentage floor: on a healthy pack it fires first.
	if [ -z "$MB_CAP" ] || [ "$MB_CAP" -lt "$BAT_RET_CAP" ]; then
		MS_BLOW=$((MS_BLOW + 1))
		mon_gauge_detail
		[ -n "$MS_LOWHOLD" ] || log "monitor: battery capacity $mb_c under $BAT_RET_CAP % (read $MS_BLOW of $BAT_READS): $mb_now (${MB_DETAIL:-no gauge detail})"
		[ "$MS_BLOW" -ge "$BAT_READS" ] && [ -z "$MON_RET" ] && ! mon_low_hold && MON_RET="battery capacity $mb_c < $BAT_RET_CAP % on $BAT_READS reads in a row: $mb_now (${MB_DETAIL:-no gauge detail})"
	else
		[ "$MS_BLOW" -gt 0 ] && log "monitor: battery capacity $MB_CAP % back within $BAT_RET_CAP %"
		MS_BLOW=0
		mon_low_hold || :
	fi
	# The voltage floor: the cell's own state under load, whatever the percentage says.
	if [ -z "$MB_MV" ] || [ "$MB_MV" -lt "$BAT_RET_MV" ]; then
		MS_BVLOW=$((MS_BVLOW + 1))
		mon_gauge_detail
		log "monitor: battery voltage $mb_v under $BAT_RET_MV mV (read $MS_BVLOW of $BAT_READS): $mb_now (${MB_DETAIL:-no gauge detail})"
		[ "$MS_BVLOW" -ge "$BAT_READS" ] && [ -z "$MON_RET" ] && MON_RET="battery voltage $mb_v < $BAT_RET_MV mV on $BAT_READS reads in a row: $mb_now (${MB_DETAIL:-no gauge detail})"
	else
		[ "$MS_BVLOW" -gt 0 ] && log "monitor: battery voltage $MB_MV mV back within $BAT_RET_MV mV"
		MS_BVLOW=0
	fi
	# Under BAT_WARN_CAP %: a warning only, for the user; nothing stops.
	if [ -n "$MB_CAP" ] && [ "$MB_CAP" -ge "$BAT_RET_CAP" ] && [ "$MB_CAP" -lt "$BAT_WARN_CAP" ]; then
		mon_note capwarn "battery capacity $MB_CAP % < $BAT_WARN_CAP %, voltage $mb_v: the return to Android follows below $BAT_RET_CAP % or $BAT_RET_MV mV"
	elif [ -n "$MB_CAP" ] && [ "$MB_CAP" -ge "$BAT_WARN_CAP" ]; then
		mon_clear capwarn
	fi
	# The temperature unreadable for GAUGE_BLIND s, on BAT_READS reads at least (one bad read after a long suspend is
	# not that): the temperature rules are blind while the charge still reads, so go back where the battery is looked
	# after. (With the charge unreadable too, the low-battery stop above has long acted.)
	if [ -z "$MB_TEMP" ]; then
		MS_TBLIND=$((MS_TBLIND + 1))
		mon_note gaugetemp "battery temp unreadable, last ${MB_TPREV:-none} (0.1 C) ($mb_src); return after ${GAUGE_BLIND}s without a reading"
		[ $((UP - MB_TLAST)) -ge "$GAUGE_BLIND" ] && [ "$MS_TBLIND" -ge "$BAT_READS" ] && [ -z "$MON_RET" ] &&
			MON_RET="battery temp unreadable for $((UP - MB_TLAST))s on $MS_TBLIND reads (limit ${GAUGE_BLIND}s; last ${MB_TPREV:-none} (0.1 C); $mb_src)"
	fi
	# Thermal zones. The kernel's own trips run the fan and throttle CPU and GPU (CPU 90 C, GPU 95 C, on 5 s
	# means); the stop levels (CPU/GPU/die 95 C, board 70 C) are only logged. At the hard level (CPU/GPU/die 110 C,
	# board 75 C) on ZONE_READS reads the client stops; the return follows if, once the client is gone or
	# ZONE_SETTLE s have passed, a zone is still at its hard level, or later at it and ZONE_RISE above the reference
	# taken then (the heat does not come from our load). If the zones fall back, the headset stays up with
	# the client stopped. At the return level (CPU/GPU/die 115 C) on ZONE_READS reads the return follows at once, in
	# host mode too. On CPU and GPU the kernel's critical trip, also 115 C, is faster (one reading); the other
	# on-die sensors have only this rule.
	if [ "$MZ_N" -gt 0 ]; then
		MZ_LAST=$UP
		MS_ZBLIND=0
		mon_clear zones "thermal zones readable again"
		[ "$MS_ZONES" = 1 ] || log "monitor: $MZ_N on-die thermal zones: log at $ZONE_STOP_CPU/$ZONE_STOP_OTHER, act at $ZONE_HARD_CPU/$ZONE_HARD_OTHER (cpu,gpu,die/board, milli-C), return at $ZONE_RET_CPU (cpu,gpu,die)"
		MS_ZONES=1
	else
		# No on-die sensor readable for ZONE_BLIND s, on ZONE_READS reads at least (one bad read after a suspend is
		# not that): the heat rules and the kernel's critical trip are blind.
		MS_ZBLIND=$((MS_ZBLIND + 1))
		mon_note zones "no thermal zone readable; return after ${ZONE_BLIND}s without one"
		[ $((UP - MZ_LAST)) -ge "$ZONE_BLIND" ] && [ "$MS_ZBLIND" -ge "$ZONE_READS" ] && [ -z "$MON_RET" ] &&
			MON_RET="no thermal zone readable for $((UP - MZ_LAST))s on $MS_ZBLIND reads (limit ${ZONE_BLIND}s)"
	fi
	# Some zones gone: logged only (the others are still judged, and the kernel runs the fan at full speed and applies
	# the clock limit whose sensor is gone); no deep sleep meanwhile (oqvr-service).
	if [ "$MZ_N" -gt 0 ] && [ -n "$MZ_GONE" ]; then
		mon_note zgone "thermal zones no longer readable (logged only, $MZ_N on-die ones still read; a CPU or GPU limit with a sensor among them applies): $MZ_GONE"
	elif [ "$MZ_N" -gt 0 ]; then
		mon_clear zgone "every thermal zone readable again"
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
	if [ -n "$MZ_RET" ]; then
		# At the return level: throttling and the client's stop have not held the heat.
		MS_ZRET=$((MS_ZRET + 1))
		[ "$MS_ZRET" -ge "$ZONE_READS" ] && [ -z "$MON_RET" ] &&
			MON_RET="zone at its return level on $MS_ZRET reads: $MZ_RET"
	else
		MS_ZRET=0
	fi
	if [ "$MS_ZSTATE" = watch ] && [ "$MCL" = running ]; then
		# Started again by the user: the load is ours again, so the rule begins anew (its stop first, then the
		# return), with this read as its first.
		log "monitor: the client runs again; the hard-level rule starts anew"
		MS_ZSTATE=idle
		[ "$MS_ZHARD" -gt 1 ] && MS_ZHARD=1
	fi
	mz_cl="the client stopped"
	[ "$MCL" = running ] && mz_cl="the client still running ${ZONE_SETTLE}s after its stop"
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
				mon_ret_hold zone "zone still at its hard level with $mz_cl: $MZ_HARD"
			else
				MS_ZREF=${MZ_HOTV:-0}
				MS_ZSTATE=watch
				log "monitor: zones under their hard level with $mz_cl (hottest ${MZ_HOT:-?} ${MZ_HOTV:-?}); reference $MS_ZREF"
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
	# Charging outside the charger driver's own guard (10.0-45.0 C, <= 4.40 V), on CHG_READS reads while the
	# gauge reports Charging: the driver's guard has failed; lithium-ion cells must not charge outside it. The
	# temperature is the driver's own last sample, on which it has already paused: a working guard never gets here.
	# Once its passes have ended (halted, or none for CHG_STALE s) that sample is an old one: the gauge's own then.
	if [ "$MC_MODE" = keepalive ] && [ -n "$MC_STATE" ] && [ "$MC_STATE" -le 4 ] && [ "$MB_ST" = Charging ]; then
		mct=${MC_T:-$MB_TEMP}
		mcu=$MC_V
		mcs="the driver's sample"
		if [ "$MC_PET" = stopped ] || { [ -n "$MC_PETS" ] && [ $((UP - MC_PETS)) -gt "$CHG_STALE" ]; }; then
			mct=$MB_TEMP
			mcu=${MB_MV:+${MB_MV}000}
			mcs="the gauge, the driver's sample is old"
		fi
		if [ -z "$mct" ] || [ "$mct" -lt "$CHG_TEMP_MIN" ] || [ "$mct" -gt "$CHG_TEMP_MAX" ] ||
		   { [ -n "$mcu" ] && [ "$mcu" -gt "$CHG_VMAX" ]; }; then
			MS_CHG=$((MS_CHG + 1))
			log "monitor: charging outside the guard (state $MC_STATE, temp ${mct:-?} (0.1 C), ${mcu:-?} uV; $mcs) (read $MS_CHG of $CHG_READS)"
			# Unplugging can't be asked of an unattended headset; Android's own driver takes the charger over.
			[ "$MS_CHG" -ge "$CHG_READS" ] && [ -z "$MON_RET" ] &&
				MON_RET="charging outside 10.0-45.0 C / 4.40 V (temp ${mct:-?} (0.1 C), ${mcu:-?} uV; $mcs)"
		else
			MS_CHG=0
		fi
	else
		MS_CHG=0
	fi
	# No charging for the rest of the boot: the battery only drains, whatever is plugged in. Logged once, and a warning
	# for the user while a cable is in (mon_state): nothing stops.
	# Also when the charger reads disabled although its watchdog was fed: the driver does not enable charging again then.
	# No status at all on CHG_READS reads: nobody knows, so the cable counts as in.
	# MC_WAIT: off for now, and the driver starts it again by itself. That is a warning too once it has lasted
	# CHG_PAUSE_TELL, since the battery drains meanwhile.
	MC_OFF=
	MC_WAIT=
	mc_end=" until the next start of Linux; the battery only drains"
	[ -n "$MC_MODE" ] && MS_CHGNONE=0
	case $MC_MODE:$MC_ST in
	keepalive:stopped)
		MC_OFF="stopped (${MC_WHY:-no reason given})"
		if [ "$MC_EN" = yes ]; then
			MC_OFF="still enabled in the charger, expected off (${MC_WHY:-no reason given})"
			mc_end="; the driver keeps trying to disable it"
		fi
		;;
	keepalive:bitten) MC_OFF="off (the charger disabled it although its watchdog was fed)" ;;
	keepalive:paused)
		MC_WAIT=${MC_WHY:-no reason given}
		case $MC_WAIT:$MC_T:$MC_V in
		*"battery temperature"*:?*:* | *"battery too hot or cold"*:?*:*)
			MC_WAIT="$MC_WAIT (${MC_T%?}.${MC_T#"${MC_T%?}"} C; on at 12-43 C)"
			;;
		*"battery voltage"*:*:????*) MC_WAIT="$MC_WAIT (${MC_V%???} mV)" ;;
		esac
		;;
	keepalive:*)
		if [ "$MC_PET" = failing ]; then
			MC_WAIT="the charger's watchdog cannot be fed"
		elif [ "$MC_ST" = charging ] && [ "$MC_EN" = no ]; then
			MC_WAIT="the charger reads it switched off, expected on"
		fi
		;;
	read-only:*)
		MC_OFF="as Android left it (the charger driver only reads)"
		mc_end=" until the charger's watchdog ends it"
		;;
	*)
		MS_CHGNONE=$((MS_CHGNONE + 1))
		if [ "$MS_CHGNONE" -ge "$CHG_READS" ]; then
			MC_OFF="not known (no status from the charger driver on $MS_CHGNONE reads)"
			mc_end=
			MC_INPUT=yes
		fi
		;;
	esac
	if [ -n "$MC_OFF" ]; then
		mon_note chgoff "charging is $MC_OFF$mc_end"
	else
		mon_clear chgoff
	fi
	if [ -n "$MC_WAIT" ]; then
		[ -n "$MS_PAUSE" ] || MS_PAUSE=$UP
		mon_note chgpause "charging is paused: $MC_WAIT; the driver starts it again"
	else
		MS_PAUSE=
		mon_clear chgpause "charging is no longer paused"
	fi
	if [ "$MC_ST" = held-at-handover ]; then
		mon_note chgheld "charging waits: ${MC_WHY:-no reason given}"
	else
		mon_clear chgheld "charging no longer waits"
	fi
	# Kernel-log faults (counted since boot by the kernel log follower). Its beat standing still for MON_KLOG_READS passes
	# in a row (passes right after a suspend left out: it had no time to run) means nobody counts any more: said once,
	# and in every sample. What was counted until then still holds.
	if [ -n "$MK_BEAT" ] && [ "$MK_BEAT" != "$MS_KBEAT" ]; then
		MS_KBEAT=$MK_BEAT
		MS_KSAME=0
	elif [ -n "$MON_AWAKE" ]; then
		MS_KSAME=$((MS_KSAME + 1))
	fi
	MON_KBLIND=
	if [ -z "$MK_OK" ] || [ "$MS_KSAME" -ge "$MON_KLOG_READS" ]; then
		MON_KBLIND=1
		mk_why="no whole count line from the follower: '$mkl'"
		[ -n "$MK_OK" ] && mk_why="the follower's beat stands still on $MS_KSAME passes, limit $MON_KLOG_READS"
		mon_note klog "kernel-log counters unavailable ($mk_why): the Oops, gauge and supply rules are blind to new lines"
	else
		mon_clear klog "kernel-log counters available"
	fi
	# A gauge configuration write was attempted: the fuel gauge must never be reconfigured.
	[ "$MK_TRIP" -gt 0 ] && [ -z "$MON_RET" ] && MON_RET="fuel-gauge write tripwire in the kernel log ($MK_TRIP)"
	# A panel bias supply fault: the kernel may no longer be in control of the panel's supplies.
	[ "$MK_LCDBF" -gt 0 ] && [ -z "$MON_RET" ] && MON_RET="panel supply fault in the kernel log ($MK_LCDBF)"
	# An Oops or BUG: the kernel kept running but may no longer be in control; stop the client, then return
	# (host mode: hold, the host returns).
	[ "$MK_OOPS" -gt 0 ] && mon_ret_hold oops "kernel Oops/BUG in the kernel log ($MK_OOPS)"
	# Logged only: gauge bus errors (the battery rules count an unreadable gauge) and the supply driver's
	# refusals.
	if [ "$MK_GENI" -gt "$MS_GENI" ]; then
		log "monitor: gauge bus error lines in the kernel log: $MK_GENI (logged only)"
		MS_GENI=$MK_GENI
	fi
	if [ "$MK_LCDBR" -gt "$MS_LCDBR" ]; then
		log "monitor: panel supply refusal lines in the kernel log: $MK_LCDBR (logged only; the driver did not switch on)"
		MS_LCDBR=$MK_LCDBR
	fi
	# The fan zone at exactly 70.000 C while every sensor reads lower is the fan sensor's fail-safe (a sensor it
	# averages went unreadable or its sampling stopped): the fan runs at full speed; logged only.
	if [ "$MZ_FAN" = 70000 ] && [ -n "$MZ_HOTV" ] && [ "$MZ_HOTV" -lt 70000 ]; then
		mon_note fanfs "fan zone at 70.000 C with every sensor lower (hottest ${MZ_HOT:-?} $MZ_HOTV): the fan sensor's fail-safe, fan at full speed (logged only)"
	else
		mon_clear fanfs
	fi
	# A fan that is missing (no pwmfan hwmon), cannot be read, or stands still while it is driven, on FAN_READS reads (it
	# turns at 2700 rpm at the idle duty 84): said once and shown in the menus, nothing stops. The hazard is heat without
	# a fan, and the zone rules above act on the heat itself.
	if [ -z "$MF_RPM" ] || [ -z "$MF_PWM" ]; then
		MS_FBLIND=$((MS_FBLIND + 1))
		[ "$MS_FBLIND" -ge "$FAN_READS" ] && mon_note fanblind "fan not readable: $MF_RAW (expected the pwmfan hwmon with a speed and a duty); nothing stops, the zone limits act on the heat"
	else
		MS_FBLIND=0
		mon_clear fanblind "fan readable again ($MF_RPM rpm at pwm $MF_PWM)"
	fi
	if [ "$MF_RPM" = 0 ] && [ "${MF_PWM:-0}" -gt 0 ]; then
		MS_FAN=$((MS_FAN + 1))
		[ "$MS_FAN" -ge "$FAN_READS" ] && mon_note fan "fan at pwm $MF_PWM reads 0 rpm (expected: turning); nothing stops, the zone limits act on the heat"
	else
		MS_FAN=0
		# Unreadable, or not driven, does not show that it turns.
		[ "${MF_RPM:-0}" -gt 0 ] && mon_clear fan "fan rpm back ($MF_RPM at pwm ${MF_PWM:-?})"
	fi
	# Out of the hard-zone hold (zones under their hard level), the note re-arms.
	[ -z "$MZ_HARD" ] && mon_clear hold_zone "zones under their hard level: the hold of the hard-zone rule ends"
	MON_RET=${MON_RET:+${MB_DEMO:+DEMO: }$MON_RET$MB_DEMO}
	MON_STOP=${MON_STOP:+${MB_DEMO:+DEMO: }$MON_STOP$MB_DEMO}
	MON_WARN=${MON_WARN:+${MB_DEMO:+DEMO: }$MON_WARN$MB_DEMO}
	[ -n "$MON_RET" ] && MON_STOP=${MON_STOP:-$MON_RET}
	# A held return: the client stops (one ask per pass while it runs, as the stop rules do).
	[ -z "$MON_RET" ] && [ -n "$MON_HELD" ] && [ "$MCL" = running ] && MON_STOP=${MON_STOP:-$MON_HELD}
	return 0
}

# MON_SAMPLE = one line for the logs (about 100 bytes).
mon_sample() {
	MON_SAMPLE="mon t=$UP bat=${MB_CAP:-?}% T=${MB_TEMP:-?} I=${MB_CUR:-?} st=${MB_ST:-?} V=${MB_MV:-?} zmax=${MZ_HOT:-?}:${MZ_HOTV:-?} fan=${MF_RPM:-?}/${MF_PWM:-?}${MZ_FAN:+ fanz=$MZ_FAN}${MZ_MEAN:+ means=$MZ_MEAN} chg=${MC_STATE:-?} client=$MCL k=$MK_OOPS/$MK_TRIP/$MK_LCDBF/$MK_GENI/$MK_LCDBR z=$MS_ZSTATE${MON_HELD:+ held=1}${MON_KBLIND:+ klog=blind}"
}

# MON_STATE = one line for the in-headset menus (MON_STATE_FILE): what the rules decided this pass, for the user to
# see. It is an output only: it decides nothing and changes no rule. The words:
#   level=none|warn|stop|held|return t=UPTIME bat=CAPACITY T=BATTERY_0.1C zmax=ZONE:MILLI_C st=GAUGE_STATUS why=KEY reason=TEXT
# return  the return to Android follows now (MON_RET)
# held    host mode: a return held, the host returns (MON_HELD)
# stop    the client is stopped (or being stopped) by a rule: the battery at its stop level, or low and charging with
#         oqvr_charge_low=on, or a zone at its hard level until the zones are back under their stop levels
# warn    a level that only warns or counts towards a stop or return: the battery at its warn level or above its
#         return level for fewer reads than needed, the capacity under its warn level, the capacity or voltage
#         under its return level or unreadable for fewer reads than needed, its temperature or every zone unreadable, a
#         zone at its stop level or a first read at its hard level, the fan driven and not turning or not readable,
#         a cable in while charging is off for the rest of the boot, or paused for longer than one bad sample takes
# none    nothing of the above
# why: return, held, batstop, zone, lowcharge, battemp, batlow, cap, gauge, zones, zhard, zstop, fan, charge, chgpause,
# none (the first that holds, in that order); reason: the rule's text (may contain blanks; always last).
# ms_rest = what the level would be about without the two battery messages (batwarn, capwarn), which stand before the
# others and would hide them: deep sleep (oqvr-service) may go on with the low-battery message alone.
mon_state() {
	ms_rest=none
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
	elif [ -n "$MS_LOWHOLD" ]; then
		ms_l=stop ms_w=lowcharge ms_r="battery low ($MB_CAP %), charging: nothing starts before $BAT_WARN_CAP %"
	elif [ "$MS_BHOT" -gt 0 ]; then
		ms_l=warn ms_w=battemp ms_r="battery temp $MB_TEMP > $BAT_RET_TEMP (0.1 C) (read $MS_BHOT of $BAT_READS)"
	elif [ "$MS_BLOW" -gt 0 ] || [ "$MS_BVLOW" -gt 0 ]; then
		ms_l=warn ms_w=batlow ms_r="battery capacity ${MB_CAP:-unreadable} % (read $MS_BLOW of $BAT_READS), voltage ${MB_MV:-unreadable} mV (read $MS_BVLOW of $BAT_READS); limits $BAT_RET_CAP %, $BAT_RET_MV mV"
	else
		case " $MS_NOTE " in
		*" gaugetemp "*) ms_l=warn ms_w=gauge ms_r="battery temp unreadable for $((UP - MB_TLAST))s (return at ${GAUGE_BLIND}s)" ;;
		*" zones "*) ms_l=warn ms_w=zones ms_r="no thermal zone readable for $((UP - MZ_LAST))s (return at ${ZONE_BLIND}s)" ;;
		*)
			if [ -n "$MZ_HARD" ]; then
				ms_l=warn ms_w=zhard ms_r="zone at its hard level (read $MS_ZHARD of $ZONE_READS): $MZ_HARD"
			elif [ -n "$MZ_STOP" ]; then
				ms_l=warn ms_w=zstop ms_r="zone at its stop level: $MZ_STOP"
			else
				case " $MS_NOTE " in
				*" fan "*) ms_l=warn ms_w=fan ms_r="the fan reads ${MF_RPM:-?} rpm at pwm ${MF_PWM:-?}, expected it to turn" ;;
				*" fanblind "*) ms_l=warn ms_w=fan ms_r="the fan is not readable: $MF_RAW" ;;
				*" chgoff "*) [ "$MC_INPUT" = yes ] && ms_l=warn ms_w=charge ms_r="charging is $MC_OFF" ;;
				*" chgpause "*)
					[ "$MC_INPUT" = yes ] && [ $((UP - MS_PAUSE)) -ge "$CHG_PAUSE_TELL" ] &&
						ms_l=warn ms_w=chgpause ms_r="not charging now: $MC_WAIT"
					;;
				esac
			fi
			;;
		esac
		ms_rest=$ms_w
		case " $MS_NOTE " in
		*" batwarn "*) ms_l=warn ms_w=battemp ms_r="battery temp ${MB_TEMP:-?} >= $BAT_WARN_TEMP (0.1 C)" ;;
		*" capwarn "*) ms_l=warn ms_w=cap ms_r="battery capacity ${MB_CAP:-?} % < $BAT_WARN_CAP %, voltage ${MB_MV:-?} mV" ;;
		esac
	fi
	MON_STATE="level=$ms_l t=$UP bat=${MB_CAP:-?} T=${MB_TEMP:-?} zmax=${MZ_HOT:-?}:${MZ_HOTV:-?} st=${MB_ST:-?} why=$ms_w reason=${ms_r:-none}"
}
# END monitor

monitor() {
	trap '' HUP INT TERM
	# Off by default: below BAT_RET_CAP % a charging battery holds instead of returning (mon_low_hold).
	MON_LOWCHG=
	grep -Eq '(^| )oqvr_charge_low=on( |$)' "$R/proc/cmdline" 2>/dev/null && MON_LOWCHG=1
	# Host mode: the Oops and hard-zone rules hold (no return) while the host's heartbeat is fresh.
	MON_HOLD=
	grep -q 'oqvr_boot_deadman=' "$R/proc/cmdline" 2>/dev/null && MON_HOLD=1
	uptime_s
	mon_init
	mon_n=0
	mon_bytes=$(wc -c 2>/dev/null < "$LOGDIR/monitor")
	mon_bytes=${mon_bytes:-0}
	mon_held=
	MON_STATE_FILE=$R/tmp/oqvr/monitor/state
	mkdir -p "$R/tmp/oqvr/monitor" 2>/dev/null
	# The thermal zones there were since the bring-up, from stage 1's monitor on
	mon_zones=
	read -r mon_zones 2>/dev/null < "$R/tmp/oqvr/monitor/zones"
	MZ_ALL=$mon_zones
	log "monitor: every ${MON_PERIOD}s; samples in $LOGDIR/monitor, every ${MON_PMSG_EVERY}th to pmsg; the menus' state line in $MON_STATE_FILE"
	[ "$MON_LOWCHG" = 1 ] && log "monitor: oqvr_charge_low=on: under $BAT_RET_CAP % the client stops and the battery charges to $BAT_WARN_CAP %; no charging, or under $BAT_RET_MV mV: the return as always"
	[ "$MON_HOLD" = 1 ] && log "monitor: host mode: the Oops and hard-zone rules stop the client and hold (the host returns) while its heartbeat is at most ${MON_HB_FRESH}s old; every other rule as on its own"
	echo "$UP" 2>/dev/null > "$R/tmp/oqvr/boot-mon-alive"
	mon_ready
	while :; do
		uptime_s
		mon_read
		if [ "$MZ_ALL" != "$mon_zones" ]; then
			mon_zones=$MZ_ALL
			echo "$mon_zones" 2>/dev/null > "$R/tmp/oqvr/monitor/zones"
		fi
		mon_demo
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
		# The pass is done: the stamp (stage 1's watchdog petter pets only while it is fresh), then the program's
		# hook.
		echo "$UP" 2>/dev/null > "$R/tmp/oqvr/boot-mon-alive"
		mon_pass_done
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
		# The next pass in MON_PERIOD s, or after a short system suspend if the program has a hook for it and it
		# did one (oqvr-service's mon_suspend).
		[ -n "$MON_SUSPEND" ] && mon_suspend && { MON_AWAKE=; continue; }
		sleep "$MON_PERIOD"
		MON_AWAKE=1
	done
}
