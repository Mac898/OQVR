#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# release-key-new.sh [DIR]: make a release signing key, once, outside every repository (its owner runs this; nothing
# else needs to read the password). DIR defaults to ~/oqvr-release-key. Creates, owner-only (umask 077):
#   DIR/oqvr-release.p12   the PKCS#12 key (RSA 4096, 30 years), alias oqvr-release
#   DIR/oqvr-release.pass  its random password (one line)
#   DIR/signer.sha256      the certificate's sha256 (public: it goes into the release notes and RELEASE_SIGNER)
# Refuses if DIR already holds a key, or lies inside a git work tree. Prints only the certificate's sha256.
# Back up DIR (both files) somewhere safe and offline: a lost key means no update can ever install over the release.
set -eu
umask 077
DIR=${1:-"$HOME/oqvr-release-key"}
command -v keytool > /dev/null || { echo "release-key-new: keytool not found (a JDK)"; exit 1; }
command -v openssl > /dev/null || { echo "release-key-new: openssl not found"; exit 1; }
mkdir -p "$DIR"
DIR=$(cd "$DIR" && pwd -P)
if [ "$(git -C "$DIR" rev-parse --is-inside-work-tree 2>/dev/null || true)" = true ]; then
	echo "release-key-new: $DIR is inside a git work tree; pick a folder outside every repository"; exit 1
fi
KS="$DIR/oqvr-release.p12" PASS="$DIR/oqvr-release.pass"
[ ! -e "$KS" ] && [ ! -e "$PASS" ] || { echo "release-key-new: $DIR already holds a key; not overwriting"; exit 1; }
chmod 700 "$DIR"
openssl rand -base64 33 | tr -d '\n=' > "$PASS"
chmod 600 "$PASS"
keytool -genkeypair -keystore "$KS" -storetype PKCS12 -storepass:file "$PASS" -alias oqvr-release \
	-keyalg RSA -keysize 4096 -validity 10950 -dname "CN=OQVR Release, O=open-quest-vr" > /dev/null 2>&1 ||
	{ rm -f "$KS" "$PASS"; echo "release-key-new: keytool failed; nothing kept"; exit 1; }
chmod 600 "$KS"
keytool -exportcert -keystore "$KS" -storetype PKCS12 -storepass:file "$PASS" -alias oqvr-release 2>/dev/null |
	openssl dgst -sha256 | sed 's/^.*= //' > "$DIR/signer.sha256"
chmod 644 "$DIR/signer.sha256"
echo "release-key-new: key made in $DIR (owner-only); certificate sha256:"
cat "$DIR/signer.sha256"
echo "Back up $DIR now (both files, offline). Never commit, upload or paste the .p12 or .pass."
