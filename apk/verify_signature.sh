#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# verify_signature.sh APK DIR: the signed APK's check in the container (apk/in-container.sh). It fails unless the APK
# verifies with APK Signature Scheme v3 and with v2, and every certificate both checks print is the same one.
# Writes DIR/verify.txt (the v3 check, with the certificates) and DIR/verify-v2.txt (the v2 check).
#
# apksigner verify checks only the schemes the platforms in its SDK range read: Android 9 (SDK 28) and later read v3
# first and ignore v2 when v3 verifies, so at the app's minimum SDK (29) it reports v2 as not verified even when the
# block is there. Android 7.0 to 8.1 (SDK 24-27) read v2 and know no v3, so the range 24-27 is the one where v2 alone
# is checked (below 24 only v1 counts, and there is no v1 here).
set -eu
[ $# -eq 2 ] || { echo "usage: verify_signature.sh APK DIR" >&2; exit 2; }
apk=$1 dir=$2
apksigner verify --min-sdk-version 29 -v --print-certs "$apk" > "$dir/verify.txt" ||
	{ echo "verify_signature: apksigner verify for v3 (SDK 29 and later) failed"; exit 1; }
grep -q 'Verified using v3 scheme (APK Signature Scheme v3): true' "$dir/verify.txt" ||
	{ echo "verify_signature: no verified APK Signature Scheme v3 signature"; exit 1; }
apksigner verify --min-sdk-version 24 --max-sdk-version 27 -v --print-certs "$apk" > "$dir/verify-v2.txt" ||
	{ echo "verify_signature: apksigner verify for v2 (SDK 24-27) failed"; exit 1; }
grep -q 'Verified using v2 scheme (APK Signature Scheme v2): true' "$dir/verify-v2.txt" ||
	{ echo "verify_signature: no verified APK Signature Scheme v2 signature"; exit 1; }
# Every signer line either check prints (once per signer, and per scheme on some versions) names the same certificate.
[ "$(cat "$dir/verify.txt" "$dir/verify-v2.txt" | grep -i 'certificate SHA-256 digest' | sed 's/.*: //' |
	sort -u | grep -c .)" = 1 ] ||
	{ echo "verify_signature: apksigner verify names other than one signing certificate"; exit 1; }
