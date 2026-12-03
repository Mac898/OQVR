#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# wifinets.sh: the Wi-Fi networks Android has saved on this headset, so the user can pick one for Linux instead of
# typing it. The app (WifiSaved.java) runs it through Magisk's su:
#
#   su -c "sh <files>/bin/wifinets.sh list"     the saved networks: names and kinds only, never a passphrase
#   su -c "sh <files>/bin/wifinets.sh psk N"    the saved passphrase of network N only (the user picked it)
#
# It only reads Android's own Wi-Fi store (the first of STORE that exists) and prints; it writes nothing and never
# changes Android's networks. `list` prints `OQVR_WIFI net N KIND SSID` per network (N from 1 in file order; KIND psk
# (WPA/WPA2 personal with a readable passphrase), sae, open, other, or unreadable (personal, but the passphrase is not
# stored as plain text); SSID as the file has it: XML-escaped, quoted text or hex) or `OQVR_WIFI none`. `psk N` prints
# one line `OQVR_WIFI_PSK N VALUE` (VALUE as the file has it) for a psk network, else nothing. The app reads that line
# into memory only, derives the key Linux needs and keeps only that (WifiCredential); it is never shown, logged or put
# in a report. Last line: `OQVR_WIFI_END RC`.
#
# Test mode: with OQVR_TEST_ROOT (a directory holding the file OQVR_TEST_ROOT) every device path is under it.
umask 077
R=
if [ -n "${OQVR_TEST_ROOT:-}" ]; then
	case $OQVR_TEST_ROOT in /?*) ;; *) echo "wifinets.sh: bad OQVR_TEST_ROOT" >&2; exit 2 ;; esac
	[ -f "$OQVR_TEST_ROOT/OQVR_TEST_ROOT" ] || { echo "wifinets.sh: OQVR_TEST_ROOT has no marker file" >&2; exit 2; }
	R=$OQVR_TEST_ROOT
fi
STORE="/data/misc/apexdata/com.android.wifi/WifiConfigStore.xml /data/misc/wifi/WifiConfigStore.xml"

[ "$(id -u 2>/dev/null)" = 0 ] || { echo "OQVR_WIFI_END 1"; exit 1; }
VERB=${1:-}
WANT=0
case $VERB in
list) ;;
psk) case ${2:-} in '' | *[!0-9]*) echo "usage: wifinets.sh psk N" >&2; exit 2 ;; esac; WANT=$2 ;;
*) echo "usage: wifinets.sh list | psk N" >&2; exit 2 ;;
esac

F=
for s in $STORE; do
	[ -f "$R$s" ] && { F=$R$s; break; }
done
if [ -z "$F" ]; then
	echo "OQVR_WIFI none"
	echo "OQVR_WIFI_END 0"
	exit 0
fi

# One element per line, as Android writes the file. Per <Network>: the SSID, the ConfigKey's security suffix and
# the PreSharedKey (plain: "quoted" or 64 hex digits).
awk -v verb="$VERB" -v want="$WANT" '
function val(s, tag) { sub(".*<string name=\"" tag "\">", "", s); sub("</string>.*", "", s); return s }
function plain(v) { return (v ~ /^&quot;.*&quot;$/) || (length(v) == 64 && v !~ /[^0-9a-fA-F]/) }
/<Network>/ { net = 1; ssid = ""; ck = ""; psk = ""; enc = 0; next }
/<\/Network>/ {
	if (!net) next
	net = 0; n++
	kind = "other"
	if (ck ~ /WPA_PSK$/) kind = (psk != "" && plain(psk) && !enc) ? "psk" : "unreadable"
	else if (ck ~ /SAE$/) kind = "sae"
	else if (ck ~ /NONE$/) kind = "open"
	if (verb == "list") print "OQVR_WIFI net " n " " kind " " ssid
	else if (n == want + 0 && kind == "psk") print "OQVR_WIFI_PSK " n " " psk
	next
}
net && /<string name="SSID">/ { ssid = val($0, "SSID") }
net && /<string name="ConfigKey">/ { ck = val($0, "ConfigKey") }
net && /<string name="PreSharedKey">/ { psk = val($0, "PreSharedKey") }
net && /<EncryptedData>/ { enc = 1 }
' "$F" 2>/dev/null
echo "OQVR_WIFI_END 0"
