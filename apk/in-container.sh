#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# in-container.sh: runs in the pinned Debian container (apk/build.sh). Builds and signs the APK from /recipe into /out
# with Debian's own Android tools only: javac (OpenJDK 11), dx (dalvik-exchange), aapt, zipalign, apksigner and the
# platform android.jar (android-sdk-platform-23). No Google SDK download, no licence to accept.
#   /recipe  this directory (read only)       /out  the output directory
#   /in/bin/         the root scripts as build.sh staged them (the package in launch.sh and userfiles.sh)
#   APK_PACKAGE, APK_LABEL  the package (checked by build.sh; another than the manifest's renames it) and its label
#   /in/rootfs.sqfs  optional root image       /in/versions.json  optional versions list (default: the recipe's)
#   /in/firmware.txt optional list of the firmware files the root image carries (`oqvr-firmware 1`, `fw NAME SHA256`)
#   /in/boot/        optional boot files for the Launch as loader_map.py staged them (kernel.img, initramfs.img,
#                    boot.dtb, loader-params.txt, loaders.json, loaders.txt and the loader(s) with their helper
#                    modules: loaders/<group>.ko with helpers/<group>/{ion_secmap,marker_read}.ko, or quest_kexec.ko
#                    with marker_read.ko and ion_secmap.ko); USER_SLOT the user settings' slot in bytes
#   /key/keystore.p12 + /key/pass              optional signing key; without it a test key is made once in /out/test-key
set -eu
[ -n "${DEBIAN_SNAPSHOT:-}" ] && {
	printf 'deb http://snapshot.debian.org/archive/debian/%s bullseye main\n' "$DEBIAN_SNAPSHOT" > /etc/apt/sources.list
	printf 'deb http://snapshot.debian.org/archive/debian-security/%s bullseye-security main\n' "$DEBIAN_SNAPSHOT" >> /etc/apt/sources.list
	rm -f /etc/apt/sources.list.d/*
}
export DEBIAN_FRONTEND=noninteractive
apt-get -o Acquire::Check-Valid-Until=false -qq update > /dev/null
apt-get -qq install --no-install-recommends openjdk-11-jdk-headless android-sdk-platform-23 dalvik-exchange aapt \
	zipalign apksigner gcc-aarch64-linux-gnu libc6-dev-arm64-cross > /dev/null
JAR=/usr/lib/android-sdk/platforms/android-23/android.jar
DX=$(command -v dalvik-exchange || command -v dx)
[ -f "$JAR" ] && [ -n "$DX" ] || { echo "in-container: android.jar or dx missing"; exit 1; }

VERSION_CODE=${VERSION_CODE:-1}
VERSION_NAME=${VERSION_NAME:-0.0.0-dev}
W=$(mktemp -d)
mkdir -p "$W/classes" "$W/dex" "$W/assets/oqvr" "$W/test"

# The password hash against known crypt strings, the launch's pure parts (Wi-Fi key, SSH settings, settings
# archive, device tree, manifest), the report's (redaction, sections, scan) and the settings file's and self-check's
# (format, damage, the start's choice, the screens' text), and what the jobs rest on (the root runner, one job at a
# time, the options, the launch's note and what follows it), on the plain JDK (test/ never goes into the APK).
javac -nowarn -encoding UTF-8 -sourcepath /recipe/src -d "$W/test" $(find /recipe/test -name '*.java' | sort)
for t in Sha512CryptTest LaunchPartsTest ReportTest StoreTest JobTest LaunchTest; do
	java -Djava.io.tmpdir="$W" -cp "$W/test" "org.openquestvr.userspace.$t"
done

# Compile against the platform jar (compile only: the headset's framework is used at run time).
find /recipe/src -name '*.java' | sort > "$W/sources"
javac -nowarn -source 1.7 -target 1.7 -encoding UTF-8 -bootclasspath "$JAR" -d "$W/classes" @"$W/sources" \
	> "$W/javac.log" 2>&1 || { cat "$W/javac.log"; echo "in-container: javac failed"; exit 1; }
find "$W/classes" -exec touch -h -d @0 {} +
"$DX" --dex --min-sdk-version=26 --output="$W/dex/classes.dex" "$W/classes"

# Assets: the versions list and the root scripts always; the root image, its firmware list and the boot files if
# given (all stored, 4 KiB aligned below). With boot files, entries.txt lists the length and sha256 of every other
# launch asset: the root script checks each file it copies out of the installed APK against it, and the app checks
# each script against it before it runs one.
cp "${VERSIONS_IN:-/recipe/versions.json}" "$W/assets/oqvr/versions.json"
mkdir -p "$W/assets/oqvr/bin"
for s in launch.sh after.sh collect.sh userfiles.sh wifinets.sh store.sh; do cp "/in/bin/$s" "$W/assets/oqvr/bin/$s"; done
# The read-write volume's tool (volume/oqvr-volume.c), static for the headset's arm64 Android; launch.sh and the app
# run it through su. Also left in /out, so build.sh checks that the APK carries exactly this file
# (volume/check-tool.sh rebuilds it with the same line to check a built APK against the source).
sh /recipe/volume/build-tool.sh "$W/assets/oqvr/bin/oqvr-volume.bin"
cp "$W/assets/oqvr/bin/oqvr-volume.bin" /out/oqvr-volume.bin
[ -f /in/firmware.txt ] && cp /in/firmware.txt "$W/assets/oqvr/firmware.txt"
if [ -f /in/rootfs.sqfs ]; then
	mkdir -p "$W/assets/qkx"
	cp /in/rootfs.sqfs "$W/assets/qkx/rootfs.sqfs"
fi
if [ -d /in/boot ]; then
	mkdir -p "$W/assets/oqvr/boot"
	cp -R /in/boot/. "$W/assets/oqvr/boot/"
	{
		echo "oqvr-boot-entries 1"
		echo "user_slot ${USER_SLOT:-32768}"
		(cd "$W/assets" && find oqvr/boot oqvr/bin oqvr/firmware.txt qkx -type f 2>/dev/null | LC_ALL=C sort |
			while read -r f; do
			echo "file $f $(stat -c %s "$f") $(sha256sum "$f" | cut -d' ' -f1)"
		done)
	} > "$W/entries.txt"
	mv "$W/entries.txt" "$W/assets/oqvr/boot/entries.txt"
fi
find "$W/assets" -exec touch -h -d @0 {} +

# Another package than the manifest's (a development build beside the release): aapt renames it in the compiled
# manifest (relative class names become the Java package's, which stays), and the label is the build's.
MANIFEST_PKG=$(sed -n 's/^ *package="\([a-z0-9_.]*\)">*$/\1/p' /recipe/AndroidManifest.xml)
PACKAGE=${APK_PACKAGE:-$MANIFEST_PKG}
cp /recipe/AndroidManifest.xml "$W/AndroidManifest.xml"
if [ -n "${APK_LABEL:-}" ]; then
	[ "$(grep -c 'android:label="open-quest-vr"' "$W/AndroidManifest.xml")" = 2 ] || { echo "in-container: labels?"; exit 1; }
	sed -i "s/android:label=\"open-quest-vr\"/android:label=\"$APK_LABEL\"/" "$W/AndroidManifest.xml"
fi
set --
[ "$PACKAGE" = "$MANIFEST_PKG" ] || set -- --rename-manifest-package "$PACKAGE"
aapt package -f -M "$W/AndroidManifest.xml" -I "$JAR" -A "$W/assets" -F "$W/unsigned.apk" "$@" \
	--version-code "$VERSION_CODE" --version-name "$VERSION_NAME" -0 sqfs -0 json -0 sh -0 img -0 dtb -0 ko \
	-0 txt -0 bin
(cd "$W/dex" && aapt add "$W/unsigned.apk" classes.dex > /dev/null)
# Every stored entry starts on a 4 KiB boundary (the userdata handoff maps the image's blocks in place).
zipalign -f 4096 "$W/unsigned.apk" "$W/aligned.apk"
zipalign -c 4096 "$W/aligned.apk"

if [ -f /key/keystore.p12 ]; then
	KS=/key/keystore.p12 PASS=/key/pass KEYKIND=${KEYKIND:-given}
else
	KS=/out/test-key/keystore.p12 PASS=/out/test-key/pass KEYKIND=test
	if [ ! -f "$KS" ]; then
		mkdir -p /out/test-key
		chmod 700 /out/test-key
		( umask 077; head -c 24 /dev/urandom | od -An -tx1 | tr -d ' \n' > "$PASS" )
		keytool -genkeypair -keystore "$KS" -storetype PKCS12 -storepass:file "$PASS" -alias test -keyalg EC \
			-keysize 256 -sigalg SHA256withECDSA -validity 10000 -dname "CN=open-quest-vr test key (not for release)" \
			> /dev/null 2>&1
		chmod 600 "$KS"
		echo "in-container: made a test signing key in the output's test-key/ (never commit it)"
	fi
fi
# APK Signature Scheme v3 (Android 9 and later read it first) is what lets a later key rotation carry a signed
# lineage; v2 stays alongside it, so tools that read only v2 still verify the APK, and v2's stripping protection
# records that a v3 signature exists. Both by the one key; no v1 (Android 10, the minimum here, never needs it).
apksigner sign --ks "$KS" --ks-pass "file:$PASS" --min-sdk-version 29 --v1-signing-enabled false \
	--v2-signing-enabled true --v3-signing-enabled true --out "$W/signed.apk" "$W/aligned.apk"
# Both schemes verified, each in its own check, and one signing certificate (verify_signature.sh says why v2 needs
# its own SDK range).
sh /recipe/verify_signature.sh "$W/signed.apk" "$W"
zipalign -c 4096 "$W/signed.apk"

cp "$W/signed.apk" /out/open-quest-vr.apk
grep -i 'certificate SHA-256 digest' "$W/verify.txt" | head -1 | sed 's/.*: //' > /out/signer-cert.sha256
{
	echo "open-quest-vr APK, version $VERSION_NAME ($VERSION_CODE), package $PACKAGE${APK_LABEL:+, label $APK_LABEL}"
	echo "image: ${IMAGE_REF:-unknown}; snapshot: ${DEBIAN_SNAPSHOT:-none}"
	echo "signing key: $KEYKIND; signer certificate sha256: $(cat /out/signer-cert.sha256)"
	echo "tools:"
	dpkg-query -W openjdk-11-jdk-headless android-sdk-platform-23 dalvik-exchange aapt zipalign apksigner \
		gcc-aarch64-linux-gnu libc6-dev-arm64-cross | sed 's/^/  /'
	echo "oqvr-volume.bin sha256: $(sha256sum /out/oqvr-volume.bin | cut -d' ' -f1)"
	echo "apksigner verify (v3, SDK 29 and later):"
	sed 's/^/  /' "$W/verify.txt"
	echo "apksigner verify (v2, SDK 24-27):"
	sed 's/^/  /' "$W/verify-v2.txt"
} > /out/BUILD-INFO.txt
rm -rf "$W"
