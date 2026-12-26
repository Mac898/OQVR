#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# check-config.sh VARIANT CONFIG: is every option of config-required.txt in CONFIG, a kernel's final .config? Prints
# each one that is not, with the value it must have, the value found and its hazard, and exits 1. VARIANT only names the
# kernel in the messages.
set -eu
[ $# -eq 2 ] || { echo "usage: check-config.sh VARIANT CONFIG" >&2; exit 2; }
LIST=$(cd "$(dirname "$0")" && pwd)/config-required.txt
for f in "$LIST" "$2"; do
	[ -s "$f" ] || { echo "check-config.sh: $1 kernel: $f is missing or empty" >&2; exit 1; }
done
VARIANT=$1 awk '
function value(name) { return name in found ? found[name] : "n" }
BEGIN { variant = ENVIRON["VARIANT"] }
FILENAME == ARGV[1] {
	if (match($0, /^CONFIG_[A-Za-z0-9_]+=/)) found[substr($0, 1, RLENGTH - 1)] = substr($0, RLENGTH + 1)
	next
}
/^#/ || /^[ \t]*$/ { next }
!/^CONFIG_[A-Za-z0-9_]+=[^ ]+( if CONFIG_[A-Za-z0-9_]+)?  # ./ {
	printf "check-config.sh: config-required.txt line %d is not NAME=VALUE [if OTHER]  # HAZARD: %s\n", FNR, $0
	bad++
	next
}
{
	lines++
	eq = index($1, "=")
	name = substr($1, 1, eq - 1)
	want = substr($1, eq + 1)
	if ($2 == "if" && value($3) !~ /^[ym]$/) next
	if (value(name) == want) next
	printf "check-config.sh: %s kernel: %s must be %s, found %s: %s\n", variant, name, want,
		name in found ? found[name] : "n (not set)", substr($0, index($0, "  # ") + 4)
	bad++
}
END {
	if (!lines) { print "check-config.sh: config-required.txt names no option"; bad++ }
	if (bad) exit 1
	printf "check-config.sh: %s kernel: the %d required options hold\n", variant, lines
}' "$2" "$LIST" >&2
