#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# release-key-check.sh: the release signing key's place and modes, before build.sh signs a release with it.
#
#   release-key-check.sh KEYSTORE PASSFILE OUT RELEASE_SIGNER
#
# Refuses (exit 1) when: either file is missing; either lies inside OUT or inside any git work tree (a key in a
# repository's folder ends up in a commit or a backup sooner or later); either is readable or writable by group or
# others; the keystore is a test key (a path with test-key in it); RELEASE_SIGNER is not a sha256 (64 hex digits,
# colons and spaces allowed). Only paths and modes are looked at: the key, its password and the keystore's contents
# are never read or printed here.
set -eu
KS=${1:-} PASS=${2:-} OUT=${3:-} SIGNER=${4:-}
die() { echo "release-key-check: $*" >&2; exit 1; }
[ -n "$KS" ] && [ -f "$KS" ] || die "KEYSTORE is not a file (a release needs its owner's key)"
[ -n "$PASS" ] && [ -f "$PASS" ] || die "KS_PASS is not a file"
s=$(echo "$SIGNER" | tr -d ' :' | tr 'A-F' 'a-f')
echo "$s" | grep -Eqx '[0-9a-f]{64}' || die "RELEASE_SIGNER is not a certificate sha256"
out=$(cd "$OUT" && pwd -P)
for f in "$KS" "$PASS"; do
	d=$(cd "$(dirname "$f")" && pwd -P)
	case $d/ in "$out"/*) die "$f lies inside the output directory" ;; esac
	case $f in *test-key*) die "$f looks like a test key" ;; esac
	if command -v git > /dev/null 2>&1 && [ "$(git -C "$d" rev-parse --is-inside-work-tree 2>/dev/null)" = true ]; then
		die "$f lies inside a git work tree; keep the release key outside every repository"
	fi
	m=$(stat -c %a "$f")
	case $m in *[1-7][0-7] | *[0-7][1-7]) die "$f is mode $m: make it 600 (owner only)" ;; esac
done
echo "release-key-check: key outside any repository, owner-only modes, expected signer ${s%"${s#????????}"}..."
