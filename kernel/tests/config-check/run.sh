#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh [CONFIG...]: check-config.sh passes a .config that has every option of config-required.txt and refuses one
# with any of them removed or changed, naming it. The .config is made from the list; each CONFIG given (a real one) goes
# through the same cases. Prints one line per failure and a summary; exits non-zero on any failure.
set -eu
K=$(cd "$(dirname "$0")/../.." && pwd)
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
n=0 bad=0
# expect RC TEXT CONFIG WHAT: the exit code, and TEXT in the output
expect() {
	n=$((n + 1)) rc=0
	sh "$K/check-config.sh" test "$3" > "$W/out" 2>&1 || rc=$?
	if [ $rc -ne "$1" ] || ! grep -qF -- "$2" "$W/out"; then
		bad=$((bad + 1))
		echo "FAIL $4: exit $rc (want $1), output without '$2':"
		cat "$W/out"
	fi
}
grep '^CONFIG_' "$K/config-required.txt" > "$W/list"
# good: what the list asks for, as Kconfig writes it, with the options its conditions name
while read -r opt word other _; do
	[ "$word" != if ] || echo "$other=m"
	case $opt in
	*=n) echo "# ${opt%=n} is not set" ;;
	*) echo "$opt" ;;
	esac
done < "$W/list" > "$W/good"
for c in "$W/good" "$@"; do
	expect 0 "options hold" "$c" "$c"
	while read -r opt word other _; do
		name=${opt%%=*} want=${opt#*=}
		grep -vE "^(# )?$name[= ]" "$c" > "$W/without" || true
		if [ "$want" = n ]; then
			expect 0 "options hold" "$W/without" "$name absent"
		else
			expect 1 "test kernel: $name must be $want, found n" "$W/without" "$name removed"
			{ cat "$W/without"; echo "# $name is not set"; } > "$W/off"
			expect 1 "test kernel: $name must be $want, found n" "$W/off" "$name off"
		fi
		# a number: also 0, its neighbours and one digit more or less
		case $want in
		*[!0-9]*) others="y m" ;;
		*) others="y m 0 $((want - 1)) $((want + 1)) ${want}0 ${want%?}" ;;
		esac
		for v in $others; do
			[ $v != "$want" ] || continue
			{ cat "$W/without"; echo "$name=$v"; } > "$W/other"
			expect 1 "test kernel: $name must be $want, found $v" "$W/other" "$name=$v"
		done
		if [ "$word" = if ]; then
			grep -v "^$other=" "$W/without" > "$W/unneeded"
			expect 0 "options hold" "$W/unneeded" "$name removed, without $other"
		fi
	done < "$W/list"
done
: > "$W/empty"
expect 1 "missing or empty" "$W/empty" "an empty .config"
expect 1 "missing or empty" "$W/none" "no .config"
echo "$((n - bad))/$n passed"
[ $bad -eq 0 ]
