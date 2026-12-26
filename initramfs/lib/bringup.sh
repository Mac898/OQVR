# SPDX-License-Identifier: GPL-3.0-or-later
# The bring-up's parts both stages run, sourced by stage 1's oqvr-init-bringup (the initramfs: the display and UFS
# groups) and stage 2's oqvr-bringup (the root image: every other group): the stage lines, the plan, the module
# loads and the group runner. The program sets, before it sources this file:
#   R            its root (empty on the headset; the test root in test mode)
#   BU_NAME      its name, the prefix of its kernel log lines
#   STAGE_ECHO   1: each stage line also goes to stdout (stage 1: the init keeps it in its log); empty: not (stage
#                2: stdout is the journal, which forwards to the kernel log, so the line is there already)
#   PLAN         the plan it reads
#   ST, LOGDIR   the stage results (NAME.status) and the log directory (the file `stages`)
# and MODDIR (where its groups' .ko files are) before its first load, and defines the group runner's hooks:
#   group_gate KIND NAME   a plan line `gate|check GROUP NAME`: 0 = passed; else GATE_WHY (a name the stage does not
#                          know fails)
#   group_checks GROUP     after a group's lines all passed: 0, or GATE_WHY
#   group_failed GROUP WHY after a group's FAIL line
# Nothing here asks which stage it runs in: each program's paths and hooks are its stage's.
# Every line that changes the device's state is marked `# writes:` for the review.
BOUND_WAIT=10

# --- output ---------------------------------------------------------------------------------------------------
kmsg() {
	if [ -z "$R" ]; then echo "$BU_NAME: $*" > /dev/kmsg 2>/dev/null; else echo "$BU_NAME: $*" >> "$R/console.log"; fi
}
uptime_f() { UPF=; read -r UPF _ 2>/dev/null < "$R/proc/uptime"; }
# stage NAME STATUS [DETAIL]: the line, its copies, and the status file the later stages read.
stage() {
	uptime_f
	l="stage $1 $2${3:+ $3} t=${UPF:-?}s"
	l=$(printf '%s' "$l" | tr -c ' -~' '?')
	kmsg "$l"
	[ -z "$STAGE_ECHO" ] || echo "$l"
	echo "$l" >> "$LOGDIR/stages" 2>/dev/null
	p=$R/dev/pmsg0
	if [ -c "$p" ] || { [ -n "$R" ] && [ -f "$p" ]; }; then
		echo "oqvr ${UPF%%.*} $l" >> "$p" 2>/dev/null
	fi
	echo "$2${3:+ $3}" > "$ST/$1.status"
}
status_of() { s=; read -r s _ 2>/dev/null < "$ST/$1.status"; echo "${s:-none}"; }

# --- the plan ---------------------------------------------------------------------------------------------------
REL=
plan_load() {
	[ -r "$PLAN" ] || { kmsg "no plan at $PLAN"; return 1; }
	REL=$(awk '$1 == "release" { print $2; exit }' "$PLAN")
	run=
	read -r run 2>/dev/null < "$R/proc/sys/kernel/osrelease"
	if [ -z "$REL" ] || [ "$run" != "$REL" ]; then
		kmsg "plan release ${REL:-none} is not the running kernel ${run:-?}: nothing loaded"
		return 1
	fi
}
pin() { awk -v k="$1" '$1 == "pin" && $2 == k { print $3; exit }' "$PLAN"; }

# 0 once platform device $1 has a driver, waiting up to BOUND_WAIT s.
bound() {
	bn=0
	while [ ! -e "$R/sys/bus/platform/devices/$1/driver" ]; do
		[ "$bn" -ge $((BOUND_WAIT * 5)) ] && return 1
		sleep 0.2
		bn=$((bn + 1))
	done
	return 0
}
# The first 12 hex digits of a sha256 for a message, or "none".
short12() { case $1 in ????????????*) echo "${1%"${1#????????????}"}" ;; *) echo none ;; esac; }
is_loaded() { grep -q "^$1 " "$R/proc/modules" 2>/dev/null; }

# modload GROUP LABEL PATH TOKENS...: the host's module-load checks, then one insmod of MODDIR/PATH. 0 = loaded or
# already loaded; 1 = not loaded (MOD_WHY says why).
modload() {
	g=$1 label=$2 path=$3
	shift 3
	name=${path##*/}
	name=$(echo "${name%.ko}" | tr - _)
	f=$MODDIR/$path
	[ -f "$f" ] || { MOD_WHY="MOD_NO_KO $path"; return 1; }
	sha=
	params=
	for w in "$@"; do
		case $w in
		sha256:*) sha=${w#sha256:} ;;
		loaded:*|bound:*) ;;
		*=*) params="$params $w" ;;
		esac
	done
	got=$(sha256sum "$f" 2>/dev/null)
	got=${got%% *}
	[ -n "$sha" ] && [ "$got" = "$sha" ] ||
		{ MOD_WHY="MOD_SHA_BAD $path (sha256 $(short12 "$got"), the plan $(short12 "$sha"))"; return 1; }
	for w in "$@"; do
		case $w in
		loaded:*) is_loaded "${w#loaded:}" || { MOD_WHY="MOD_NEED_MISSING $w"; return 1; } ;;
		bound:*) bound "${w#bound:}" || { MOD_WHY="MOD_NEED_MISSING $w (after ${BOUND_WAIT}s)"; return 1; } ;;
		esac
	done
	if is_loaded "$name"; then
		echo "MOD $g $label already"
		return 0
	fi
	# writes: one module load, the plan's file (sha256 checked above) with the plan's parameters only
	merr=$(insmod "$f"$params 2>&1 > /dev/null)
	r=$?
	[ -z "$merr" ] || printf '%s\n' "$merr" >> "$ST/insmod.err"
	echo "MOD $g $label rc=$r"
	[ "$r" = 0 ] && return 0
	# Another group loaded the same file at the same time (groups run side by side; the kernel loads a module once
	# and refuses the second load as existing): loaded is loaded.
	if is_loaded "$name"; then
		echo "MOD $g $label already (loaded beside)"
		return 0
	fi
	MOD_WHY="MOD_INSMOD $name rc=$r${merr:+: $(printf '%s' "$merr" | tail -n 1 | cut -c 1-100)}"
	return 1
}

# group NAME: the plan's lines of group NAME in order (its loads, gates and checks); then the program's checks; one
# stage line. A failed load or gate stops the group there: its later lines are never run.
group() {
	g=$1
	n=0
	ok=1
	why=
	while read -r kind pg rest <&3; do
		[ "$pg" = "$g" ] || continue
		case $kind in
		mod)
			# shellcheck disable=SC2086
			if ! modload "$g" $rest < /dev/null; then ok=; why="${rest%% *}: $MOD_WHY"; break; fi
			n=$((n + 1))
			;;
		gate|check)
			group_gate "$kind" "$rest" < /dev/null || { ok=; why=$GATE_WHY; break; }
			;;
		esac
	done 3< "$PLAN"
	if [ -n "$ok" ]; then
		group_checks "$g" < /dev/null || { ok=; why=$GATE_WHY; }
	fi
	if [ -n "$ok" ]; then
		stage "$g" ok "$n modules"
		return 0
	fi
	stage "$g" FAIL "$why"
	group_failed "$g" "$why"
	return 1
}
