#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# image-key-new.sh [DIR]: make the key that signs the system images of headsets with an unlocked bootloader
# (system-image.py), once, outside every repository. Its owner runs this; openssl asks for a passphrase, twice. It is
# another key than the app's (apk/release-key-new.sh) and the packages' (package-key-new.sh). DIR defaults to
# ~/oqvr-release-key/image, owner-only (umask 077):
#   DIR/oqvr-image.pem          the key (Ed25519), locked with the passphrase
#   DIR/oqvr-image-pub.pem      the public key: it goes into the installer's page and the headset's own check
# Refuses if DIR already holds a key, or lies inside a git work tree. Prints only the public key.
# Back up DIR offline and keep the passphrase somewhere else: installed headsets take system images from this key only.
set -eu
umask 077
DIR=${1:-"$HOME/oqvr-release-key/image"}
die() { echo "image-key-new: $*" >&2; exit 1; }
command -v openssl > /dev/null || die "openssl not found (version 3)"
mkdir -p "$DIR"
DIR=$(cd "$DIR" && pwd -P)
[ "$(git -C "$DIR" rev-parse --is-inside-work-tree 2>/dev/null || true)" != true ] ||
	die "$DIR is inside a git work tree; pick a folder outside every repository"
KEY=$DIR/oqvr-image.pem PUB=$DIR/oqvr-image-pub.pem
for f in "$KEY" "$PUB"; do [ ! -e "$f" ] || die "$f exists; not overwriting a key"; done
chmod 700 "$DIR"
# Only what this run made: neither file was there before.
trap 'rm -f "$KEY" "$PUB"; die "stopped; nothing kept"' INT TERM HUP
openssl genpkey -algorithm ed25519 -aes-256-cbc -out "$KEY" || { rm -f "$KEY"; die "openssl failed; nothing kept"; }
grep -q ENCRYPTED "$KEY" || { rm -f "$KEY"; die "a passphrase is needed; nothing kept"; }
echo "The passphrase once more, to write the public key:" >&2
openssl pkey -in "$KEY" -pubout -out "$PUB" && [ -s "$PUB" ] || { rm -f "$KEY" "$PUB"; die "no usable key; nothing kept"; }
chmod 644 "$PUB"
echo "image key made in $DIR; its public key:"
cat "$PUB"
