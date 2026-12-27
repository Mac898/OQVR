#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# store.sh: the app's own directory in Android's storage, /data/misc/oqvr (the read-write volume, the add-on image
# and the app's settings file). It is made through su, outside the app's private data, so it stays when the app is
# removed. The app runs it through su:
#
#   su -c "sh <files>/bin/store.sh read"     the settings file's lines (read only)
#   su -c "sh <files>/bin/store.sh write FOUND [keep]"  the settings file replaced by the text on standard input;
#                                            FOUND is what the read right before it found (its fact settings_found),
#                                            keep: the app could not take that file's settings
#   su -c "sh <files>/bin/store.sh info"     what the directory holds, with sizes, and the free space (read only)
#   su -c "sh <files>/bin/store.sh delete"   everything in the directory removed, then the directory itself
#
# The settings file (D/settings, root's, 0600) is text the app makes (SettingsStore.java): the first line
# `oqvr-settings 1`, then `opt KEY VALUE` and `file NAME BASE64` lines, and last `end SHA256`, the sha256 of every
# byte before that line. `write` reads at most MAX bytes into D/settings.new, refuses text without that first line
# or whose end line does not match, then syncs and renames it over D/settings (one rename in the same directory: the
# old file or the new one, never a mix). It replaces only what the app has read: FOUND is `none` (no file), the sha256
# of the file, or `unusable` (a link, not a regular file, too large, or its bytes cannot be read), and anything else at
# D/settings now is a stop. A file that is unusable, whose first or end line is wrong, or that comes with `keep` is never
# removed: it is renamed to D/settings.damaged (or .damaged-2 and so on: a free name) first. It makes D (0700) if it is not there: the same plain mkdir under
# /data/misc as the volume tool's, so the directory inherits /data/misc's encryption policy as the volume needs.
#
# `delete` removes every entry directly in D by its name in that fixed directory: regular files, and links as links
# (never what they point to). A directory inside D is not made by the app and is left, named. Then D itself is
# removed when it is empty.
#
# `write` and `delete` refuse while a launch is staged: root's staging directory or one of the loader's input names
# under /data/local/tmp (launch.sh's SD_NAME and PUBLISHED) is there. That is the window between the launch's
# prepare step and the jump, or a launch whose clean-up has not run; the launch then checks or hands the volume to
# the loader. Linux itself never runs while Android does, so it never has the volume open when this runs.
#
# Every line it prints for the app: `OQVR_STORE ok|info|warn|stop STEP TEXT`, `OQVR_STORE_FACT KEY VALUE`,
# `OQVR_STORE_DATA LINE` (read: the file's lines), and last `OQVR_STORE_END RC`.
#
# What it writes: D, D/settings, D/settings.new and D/settings.damaged* (write); removes the entries of D and D (delete). Nothing else.
# Test mode: with OQVR_TEST_ROOT (a directory holding the file OQVR_TEST_ROOT) every device path is under it.
umask 077
T=/data/local/tmp
P=/data/misc
D=$P/oqvr
NAME=settings
MAX=262144                   # the settings file's largest size in bytes (the app's settings are a few KiB)
HEADER="oqvr-settings 1"
# launch.sh's root staging directory and the loader's input names under /data/local/tmp (its SD_NAME and PUBLISHED)
LAUNCH_NAMES="qkx-stage qkx-Image qkx-initramfs qkx-boot.dtb qkx-manifest.json qkx-user.cpio"

R=
if [ -n "${OQVR_TEST_ROOT:-}" ]; then
	case $OQVR_TEST_ROOT in /?*) ;; *) echo "store.sh: bad OQVR_TEST_ROOT" >&2; exit 2 ;; esac
	[ -f "$OQVR_TEST_ROOT/OQVR_TEST_ROOT" ] || { echo "store.sh: OQVR_TEST_ROOT has no marker file" >&2; exit 2; }
	R=$OQVR_TEST_ROOT
fi
OWNER=0                      # D's owner (test mode: the test's user)
[ -n "$R" ] && OWNER=${OQVR_TEST_OWNER:-0}
DR=$R$D
F=$DR/$NAME
TMP=$DR/$NAME.new

say() { echo "OQVR_STORE $1 $2 $3"; }
fact() { echo "OQVR_STORE_FACT $1 $2"; }
end() { echo "OQVR_STORE_END $1"; exit "$1"; }
nogo() { say stop "$1" "$2"; end 1; }
size_of() { stat -c %s "$1" 2>/dev/null; }
short() { case $1 in ????????????*) echo "${1%"${1#????????????}"}" ;; *) echo "$1" ;; esac; }
# FILE (or a directory's entries) onto the storage. Only that file: a whole `sync` would also wait for a volume being
# written, for minutes. Without an fsync command, the whole one.
settle() { fsync "$1" 2>/dev/null || sync; }
# A name for a message: anything but letters, digits and ._- shown as ?.
shown() { printf '%s' "$1" | tr -c 'A-Za-z0-9._-' '?'; }
# What an entry of D is, by its fixed name.
kind() {
	case $1 in
	rw-volume.img) echo volume ;;
	rw-volume.new) echo volume-unfinished ;;
	addon.sqfs) echo addon ;;
	addon.new) echo addon-unfinished ;;
	"$NAME") echo settings ;;
	"$NAME.new") echo settings-unfinished ;;
	"$NAME.damaged"*) echo settings-damaged ;;
	*) echo other ;;
	esac
}

# A launch staged or not cleaned up: the names launch.sh writes under /data/local/tmp.
launch_guard() {
	for n in $LAUNCH_NAMES; do
		if [ -e "$R$T/$n" ] || [ -L "$R$T/$n" ]; then
			nogo launch "a launch is in progress or its clean-up has not run ($T/$n is there): nothing changed. Press Remove staged files on the Advanced page, or restart the headset, then try again"
		fi
	done
}

# D as it must be when it is there: root's directory, not a link. Returns 1 when it is not there.
dir_ok() {
	[ -L "$DR" ] && nogo dir "$D is a link, not the app's directory: nothing read or changed"
	[ -e "$DR" ] || return 1
	[ -d "$DR" ] || nogo dir "$D is not a directory: nothing read or changed"
	[ "$(stat -c %u "$DR" 2>/dev/null)" = "$OWNER" ] || nogo dir "$D is not root's: nothing read or changed"
	return 0
}

# What is at D/settings (D is there): FOUND none, unusable (with WHY) or the file's sha256; N its size.
look() {
	FOUND=unusable WHY= N=
	if [ -L "$F" ]; then
		WHY="a link"
	elif [ ! -e "$F" ]; then
		FOUND=none
	elif [ ! -f "$F" ]; then
		WHY="not a regular file"
	else
		N=$(size_of "$F")
		case ${N:-x} in *[!0-9]*) WHY="its size cannot be read"; return ;; esac
		[ "$N" -le "$MAX" ] || { WHY="$N bytes, more than $MAX"; return; }
		s=$(sha256sum "$F" 2>/dev/null | { read -r s _; echo "$s"; })
		if [ ${#s} = 64 ]; then FOUND=$s; else WHY="its $N bytes cannot be read"; fi
	fi
}
# Whether FILE has the first line and the end line of a whole settings file.
whole() {
	want=$(sed '$d' "$1" | sha256sum | { read -r s _; echo "$s"; })
	[ "$(head -n 1 "$1")" = "$HEADER" ] && [ -n "$want" ] && [ "$(tail -n 1 "$1")" = "end $want" ]
}

v_read() {
	if dir_ok; then look; else FOUND=none; fi
	fact settings_found "$FOUND"
	case $FOUND in
	none)
		fact settings none
		say ok read "no settings file"
		;;
	unusable)
		fact settings unusable
		fact settings_why "$WHY"
		say warn read "$D/$NAME is unusable: $WHY"
		;;
	*)
		fact settings there
		fact settings_size "$N"
		sed 's/^/OQVR_STORE_DATA /' "$F" || nogo read "$D/$NAME could not be read"
		say ok read "$N bytes"
		;;
	esac
	end 0
}

# What is at D/settings and is no whole settings file, under a free name beside it.
keep_aside() {
	i=1 k=$NAME.damaged
	while [ -e "$DR/$k" ] || [ -L "$DR/$k" ]; do
		i=$((i + 1))
		k=$NAME.damaged-$i
		[ $i -le 99 ] || nogo write "$D holds $((i - 1)) damaged settings files already: not written"
	done
	# writes: D/settings renamed in its directory, its contents as they are (a link itself, never what it points to)
	mv "$F" "$DR/$k" || nogo write "cannot rename $D/$NAME to $D/$k: not replaced"
	fact settings_kept "$D/$k"
	say warn write "the unusable or damaged settings file is kept as $D/$k"
}

v_write() {
	case ${1:-} in
	none | unusable) ;;
	*[!0-9a-f]* | '') nogo write "what the read found is missing: nothing written" ;;
	*) [ ${#1} = 64 ] || nogo write "what the read found is malformed: nothing written" ;;
	esac
	launch_guard
	if ! dir_ok; then
		[ -d "$R$P" ] && [ ! -L "$R$P" ] || nogo dir "$P is not a directory"
		# writes: the app's directory /data/misc/oqvr (0700), when it is not there yet
		mkdir -m 700 "$DR" 2>/dev/null || nogo dir "cannot make $D"
		dir_ok || nogo dir "$D is not there after mkdir"
	fi
	look
	[ "$FOUND" = "$1" ] || nogo write "$D/$NAME is not what was read (now $(short "$FOUND"), read $(short "$1")): not replaced"
	# writes: D/settings.new (a leftover, or a link there, is removed first; never followed)
	rm -f "$TMP" 2>/dev/null
	[ -e "$TMP" ] || [ -L "$TMP" ] && nogo write "cannot remove $D/$NAME.new"
	head -c $((MAX + 1)) > "$TMP" || { rm -f "$TMP"; nogo write "cannot write $D/$NAME.new"; }
	n=$(size_of "$TMP")
	case ${n:-x} in *[!0-9]*) rm -f "$TMP"; nogo write "$D/$NAME.new: size unreadable" ;; esac
	[ "$n" -le "$MAX" ] || { rm -f "$TMP"; nogo write "the settings are more than $MAX bytes: not written"; }
	[ "$(head -n 1 "$TMP")" = "$HEADER" ] || { rm -f "$TMP"; nogo write "not a settings file (no '$HEADER' line): not written"; }
	whole "$TMP" ||
		{ rm -f "$TMP"; nogo write "the settings text is cut short or changed (its end line does not match): not written"; }
	chmod 600 "$TMP" 2>/dev/null
	[ -n "$R" ] || chown 0:0 "$TMP" 2>/dev/null
	settle "$TMP"
	if [ "$FOUND" != none ] && { [ "$FOUND" = unusable ] || [ "${2:-}" = keep ] || ! whole "$F"; }; then keep_aside; fi
	# writes: D/settings, by one rename in the same directory
	mv -f "$TMP" "$F" || { rm -f "$TMP"; nogo write "cannot rename $D/$NAME.new to $D/$NAME"; }
	settle "$DR"
	fact settings_size "$n"
	say ok write "$D/$NAME, $n bytes"
	end 0
}

# Facts: free (bytes free for the app in Android's storage), userdata (its size), storage none|there, one
# `entry KIND BYTES NAME` per entry of D (KIND from its name; link and dir for those), storage_bytes (their sum).
v_info() {
	set -- $(stat -f -c '%a %b %S' "$R/data" 2>/dev/null)
	if [ $# = 3 ]; then
		fact free "$(awk -v a="$1" -v s="$3" 'BEGIN { printf "%.0f", a * s }')"
		fact userdata "$(awk -v b="$2" -v s="$3" 'BEGIN { printf "%.0f", b * s }')"
	else
		say warn info "the free space of /data is unreadable"
	fi
	if ! dir_ok; then
		fact storage none
		say ok info "$D is not there"
		end 0
	fi
	fact storage there
	total=0
	for f in "$DR"/* "$DR"/.[!.]* "$DR"/..?*; do
		[ -e "$f" ] || [ -L "$f" ] || continue
		b=${f##*/}
		if [ -L "$f" ]; then
			k=link n=0
		elif [ -d "$f" ]; then
			k=dir n=0
		else
			k=$(kind "$b")
			n=$(size_of "$f")
			case ${n:-x} in *[!0-9]*) n=0 ;; esac
		fi
		fact entry "$k $n $(shown "$b")"
		total=$(awk -v t="$total" -v n="$n" 'BEGIN { printf "%.0f", t + n }')
	done
	fact storage_bytes "$total"
	say ok info "$D holds $total bytes"
	end 0
}

v_delete() {
	launch_guard
	if ! dir_ok; then
		fact deleted_bytes 0
		say ok delete "$D is not there: nothing to remove"
		end 0
	fi
	total=0
	left=
	for f in "$DR"/* "$DR"/.[!.]* "$DR"/..?*; do
		[ -e "$f" ] || [ -L "$f" ] || continue
		b=${f##*/}
		case $b in */* | '' | . | ..) continue ;; esac
		if [ -L "$f" ]; then
			# writes: removes a link in D (the link only)
			rm -f "$DR/$b" && fact removed "link 0 $(shown "$b")" || left="$left $(shown "$b")"
		elif [ -d "$f" ]; then
			left="$left $(shown "$b")(a directory)"
		else
			n=$(size_of "$f")
			case ${n:-x} in *[!0-9]*) n=0 ;; esac
			# writes: removes one file in D by its name there
			if rm -f "$DR/$b" && [ ! -e "$DR/$b" ]; then
				fact removed "$(kind "$b") $n $(shown "$b")"
				total=$(awk -v t="$total" -v n="$n" 'BEGIN { printf "%.0f", t + n }')
			else
				left="$left $(shown "$b")"
			fi
		fi
	done
	fact deleted_bytes "$total"
	if [ -n "$left" ]; then
		say warn delete "left in $D:$left"
		nogo delete "not everything was removed"
	fi
	# writes: removes D itself once it is empty
	rmdir "$DR" 2>/dev/null || nogo delete "$D could not be removed"
	say ok delete "$D removed ($total bytes)"
	end 0
}

[ "$(id -u 2>/dev/null)" = 0 ] || { say stop root "not running as root"; end 1; }
case ${1:-} in
read | info | delete) "v_$1" ;;
write) v_write "${2:-}" "${3:-}" ;;
*) echo "usage: store.sh read | write FOUND [keep] | info | delete" >&2; exit 2 ;;
esac
