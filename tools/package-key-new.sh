#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# package-key-new.sh [DIR]: make the OpenPGP key that signs the package feed, once, outside every repository. Its owner
# runs this; GnuPG asks for a passphrase, twice. It is another key than the app's (apk/release-key-new.sh). DIR defaults
# to ~/oqvr-release-key/package and becomes a GnuPG home directory, owner-only (umask 077):
#   DIR/private-keys-v1.d       the key (Ed25519, signing only, no expiry), locked with the passphrase
#   DIR/openpgp-revocs.d        its revocation certificate
#   DIR/oqvr-packages.gpg       the public key: it goes into the image, and publish-packages.py checks with it
#   DIR/fingerprint             its fingerprint (public)
# Refuses if DIR already holds a key, or lies inside a git work tree. Prints only the fingerprint.
# Back up DIR offline and keep the passphrase somewhere else: headsets take package updates from this key only.
set -eu
umask 077
DIR=${1:-"$HOME/oqvr-release-key/package"}
die() { echo "package-key-new: $*" >&2; exit 1; }
for t in gpg gpgconf; do command -v $t > /dev/null || die "$t not found (GnuPG 2.2 or newer)"; done
mkdir -p "$DIR"
DIR=$(cd "$DIR" && pwd -P)
[ "$(git -C "$DIR" rev-parse --is-inside-work-tree 2>/dev/null || true)" != true ] ||
	die "$DIR is inside a git work tree; pick a folder outside every repository"
for f in private-keys-v1.d openpgp-revocs.d public-keys.d pubring.kbx pubring.gpg trustdb.gpg oqvr-packages.gpg fingerprint; do
	[ ! -e "$DIR/$f" ] || die "$DIR already holds a key ($f); not overwriting"
done
chmod 700 "$DIR"
GPG_TTY=$(tty) || GPG_TTY=
export GPG_TTY
# Only what this run made: nothing of these names was there before.
undo() {
	gpgconf --homedir "$DIR" --kill all 2>/dev/null || true
	rm -rf "$DIR/private-keys-v1.d" "$DIR/openpgp-revocs.d" "$DIR/public-keys.d"
	rm -f "$DIR/pubring.kbx" "$DIR/pubring.kbx~" "$DIR/trustdb.gpg" "$DIR/oqvr-packages.gpg" "$DIR/fingerprint" "$DIR/gpg.log"
}
trap 'undo; die "stopped; nothing kept"' INT TERM HUP
gpg --homedir "$DIR" --batch --quiet --quick-generate-key "OQVR packages" ed25519 sign never 2> "$DIR/gpg.log" || {
	sed 's/^/  /' "$DIR/gpg.log" >&2
	undo
	die "gpg failed; nothing kept"
}
rm -f "$DIR/gpg.log"
# GnuPG lets an empty passphrase through after a warning.
grep -q protected-private-key "$DIR"/private-keys-v1.d/*.key || { undo; die "a passphrase is needed; nothing kept"; }
gpg --homedir "$DIR" --batch --with-colons --list-keys 2>/dev/null | sed -n 's/^fpr:*\([0-9A-F]*\):$/\1/p' > "$DIR/fingerprint"
gpg --homedir "$DIR" --batch --quiet --export > "$DIR/oqvr-packages.gpg" 2>/dev/null
{ grep -Eqx '[0-9A-F]{40}' "$DIR/fingerprint" && [ -s "$DIR/oqvr-packages.gpg" ]; } || { undo; die "no usable key; nothing kept"; }
chmod 644 "$DIR/fingerprint" "$DIR/oqvr-packages.gpg"
gpgconf --homedir "$DIR" --kill all 2>/dev/null || true
trap - INT TERM HUP
open=$(find "$DIR" ! -type s -perm /077 ! -name fingerprint ! -name oqvr-packages.gpg)
[ -z "$open" ] || die "others can read $open: make it owner-only before you use the key"
cat "$DIR/fingerprint"
