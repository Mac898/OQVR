# SPDX-License-Identifier: GPL-3.0-or-later
# The warm return to Android, sourced by stage 1's oqvr-init-return and stage 2's oqvr-return (each one its own
# program, run only in its own stage). The program sets, before it sources this file:
#   R            its root (empty on the headset; the test root in test mode)
#   RET_NAME     its name, the prefix of every log line
#   RET_ECHO     1: each log line also goes to stdout (stage 1: the init's console); empty: not (stage 2: stdout is
#                the journal, which forwards to the kernel log, so the line is there already)
# and defines three hooks, run in this order by ret_run:
#   ret_wake        before the reason is logged (stage 2: the power key's sleep woken; stage 1: nothing)
#   ret_close_wait  sets RET_CLOSE_WAIT, the seconds the panic path waits for ret_close on top of WARM_WAIT
#   ret_close       in the background job, before the trigger (stage 2: the read-write volume's close, which writes out
#                   what is waiting; stage 1: nothing, RET_CLOSE_WAIT 0). No sync here: that volume is the only writable
#                   storage, and a sync before its writers end only takes from the time its close has
# and may define two more:
#   ret_late WHY    just before the panic path (stage 2: a record that the volume was not closed; stage 1: nothing)
#   ret_stale       removes the lock of a return that is gone (stage 1: nothing)
# ret_run REASON | --request: the steps (each program's header has them in full):
#   1. one return at a time (the lock /tmp/oqvr/boot-warm.lock, which also turns the status LED to the return colour
#      and stops an LED code); a second caller only logs and holds, and goes on itself if the first one is gone
#      (ret_stale, every HOLD_CHECK s). A lock that cannot be made (no memory or inode left) does not stop the
#      return: it goes on without one;
#   2. ret_wake;
#   3. the reason in the kernel log (the OQVR-BOOT-WARM-MARKER line at the error level, so the pstore console keeps
#      it whatever console level a client set) and in pmsg (`return: REASON`, read from pstore after the return);
#   4. in the background: ret_close, then `r` to /proc/oqvr_boot_warm_reset (PON warm reset + PS_HOLD; the
#      kernel re-arms the watchdog with its own short timeout first);
#   5. if the device is still up WARM_WAIT (+ RET_CLOSE_WAIT) s later: the kernel's panic path (sysrq c). If the
#      trigger is not armed: ret_close as in step 4, for at most the same time, then the panic path; at a
#      critical thermal trip (thermal-critical) the panic path at once. No task runs after it and nobody pets the
#      APSS watchdog; with quest2_warm_reset.oqvr_boot_on_panic=1 the panic ends in the warm reset, else panic=N
#      restarts or the watchdog bites.
# Prototype (qemu): /etc/oqvr/proto present = log what would be written, then power the VM off (sysrq o).
# Writes: /tmp/oqvr (its own state), /dev/kmsg, /dev/pmsg0, /proc/oqvr_boot_warm_reset, /proc/sysrq-trigger, and
# whatever the program's ret_close writes. Every wait is bounded. No reboot, no kexec.
WARM_WAIT=10
HOLD_CHECK=5
RET_WHY_MAX=160
T=$R/tmp/oqvr
mkdir -p "$T" 2>/dev/null

up() { UPF=; read -r UPF _ 2>/dev/null < "$R/proc/uptime"; }
log() {
	up
	if [ -n "$R" ]; then echo "$RET_NAME: [${UPF:-?}s] $*" >> "$R/console.log"; return 0; fi
	# At the error level, so the pstore console keeps the line whatever console level a client set.
	echo "<3>$RET_NAME: [${UPF:-?}s] $*" > /dev/kmsg 2>/dev/null
	[ -z "$RET_ECHO" ] || echo "$RET_NAME: [${UPF:-?}s] $*"
	return 0
}
pmsg() {
	p=$R/dev/pmsg0
	if [ -c "$p" ] || { [ -n "$R" ] && [ -f "$p" ]; }; then
		up
		echo "oqvr ${UPF%%.*} $(printf '%s' "$*" | tr -c ' -~' '?')" >> "$p" 2>/dev/null
	fi
	return 0
}
hold() { while :; do sleep 3600; done; }
ret_late() { :; }
ret_stale() { :; }
panic_path() {
	log "panic path: $1"
	ret_late "$1"
	pmsg "return: panic path: $1"
	if [ -n "$R" ]; then echo c >> "$R/proc/sysrq-trigger"; else echo c > /proc/sysrq-trigger; fi
	hold
}

ret_run() {
	case ${1:-} in
	--request)
		why=$(head -c "$RET_WHY_MAX" "$T/boot-return" 2>/dev/null | head -n 1 | tr -d '\r\n')
		reason="return-android requested${why:+: $why}"
		;;
	'') reason=unknown ;;
	*) reason=$* ;;
	esac
	reason=$(printf '%.200s' "$reason" | tr -c ' -~' '?')

	held=
	while ! mkdir "$T/boot-warm.lock" 2>/dev/null && [ -d "$T/boot-warm.lock" ]; do
		[ -n "$held" ] || log "return requested ($reason) while one is in progress: $(cat "$T/boot-warm" 2>/dev/null)"
		held=1
		sleep "$HOLD_CHECK"
		ret_stale
	done
	[ -d "$T/boot-warm.lock" ] || log "no return lock ($T/boot-warm.lock cannot be made); returning without one"
	up
	echo "$reason (uptime ${UPF%%.*}s)" 2>/dev/null > "$T/boot-warm"
	ret_wake "$reason"

	pmsg "return: $reason"
	bid=
	read -r bid 2>/dev/null < "$R/proc/sys/kernel/random/boot_id"
	li=
	read -r li 2>/dev/null < "$T/launch-id"
	case $li in ''|*[!0-9a-z]*) li=none ;; esac
	# The boot's identity line again (stage 1 wrote the first at the start), next to the marker, for a log whose
	# start the console's ring has dropped by now.
	log "OQVR-BOOT-ID ${bid:-no-boot-id} launch=$li"
	up
	log "OQVR-BOOT-WARM-MARKER ${bid:-no-boot-id} ${UPF:-no-uptime}"
	log "return to Android: $reason"

	if [ -e "$R/etc/oqvr/proto" ]; then
		log "prototype: would close the volume, write r to /proc/oqvr_boot_warm_reset, else take the panic path"
		log "OQVR-PROTO-RETURN $reason"
		sync
		echo o > /proc/sysrq-trigger
		hold
	fi

	wr=
	read -r wr 2>/dev/null < "$R/proc/oqvr_boot_warm_reset"
	na=
	if [ "$wr" != armed ]; then
		na="no /proc/oqvr_boot_warm_reset (kernel without quest2-warm-reset)"
		[ ! -e "$R/proc/oqvr_boot_warm_reset" ] || na="/proc/oqvr_boot_warm_reset says '$wr' (not armed)"
	fi
	case $na,$reason in ?*,thermal-critical*) panic_path "$na" ;; esac

	RET_CLOSE_WAIT=0
	ret_close_wait
	ww=$((WARM_WAIT + RET_CLOSE_WAIT))
	if [ -n "$na" ]; then
		log "$na: the closes (at most ${ww}s), then the panic path"
		(
			ret_close
			: > "$T/boot-closed"
		) < /dev/null > /dev/null 2>&1 &
		n=0
		while [ "$n" -lt "$ww" ] && [ ! -e "$T/boot-closed" ]; do sleep 1; n=$((n + 1)); done
		panic_path "$na"
	fi
	log "the closes, then r to /proc/oqvr_boot_warm_reset (PON WARM + PS_HOLD); the panic path in ${ww}s"
	(
		ret_close
		printf r > "$R/proc/oqvr_boot_warm_reset"
	) < /dev/null > /dev/null 2>&1 &
	# Count-based 1 s steps: a child's exit (SIGCHLD) can cut a BusyBox sleep short.
	n=0
	while [ "$n" -lt "$ww" ]; do sleep 1; n=$((n + 1)); done
	panic_path "no warm reset within ${ww}s"
}
