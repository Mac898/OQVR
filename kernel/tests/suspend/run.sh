#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC [WORKDIR]: suspends a virtual machine (QEMU, x86, KVM) that runs a kernel tree with the series applied.
# It has a UFS disk in read-only mode and a DRM display with the framebuffer console, and checks that
#   - a display that is off because the console is blanked stays off through a resume, and an unblank lights and
#     redraws it; a lit one is lit again;
#   - the resume asks the UFS device for no change (no refused query);
#   - after `drop_caches` a file of a loop-mounted squashfs comes from the disk again, and not before.
# The suspend is the core's `devices` test level: every device suspends and resumes, the machine stays awake.
# Needs qemu-system-x86_64 with the ufs device, /dev/kvm, a static busybox, mksquashfs. About 3 minutes to build.
# Exits non-zero on any failure. WORKDIR keeps the build (default: a temporary directory).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
KSRC=$(cd "${1:?usage: run.sh KSRC [WORKDIR]}" && pwd)
if [ -n "${2:-}" ]; then mkdir -p "$2"; W=$(cd "$2" && pwd); else W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; fi
O=$W/obj
mkdir -p "$O" "$W/root/bin" "$W/root/dev" "$W/root/proc" "$W/root/sys" "$W/root/mnt" "$W/files"
export LC_ALL=C
unset ARCH CROSS_COMPILE
make -s -C "$KSRC" O="$O" x86_64_defconfig
"$KSRC/scripts/config" --file "$O/.config" -d MODULES -d DRM_I915 -d SOUND -d NETDEVICES -d USB_SUPPORT \
	-e DRM_BOCHS -e DRM_FBDEV_EMULATION -e FB_DEVICE -e FRAMEBUFFER_CONSOLE -e SUSPEND -e PM_DEBUG \
	-e SCSI_UFSHCD -e SCSI_UFSHCD_PCI -e SCSI_UFSHCD_READ_ONLY -e SQUASHFS -e SQUASHFS_ZLIB -e BLK_DEV_LOOP \
	-e DEVTMPFS -e DEBUG_FS
make -s -C "$KSRC" O="$O" olddefconfig
nice make -s -C "$KSRC" O="$O" -j"${JOBS:-8}" bzImage

cat > "$W/vtblank.c" <<'EOF'
#include <fcntl.h>
#include <linux/tiocl.h>
#include <string.h>
#include <sys/ioctl.h>
int main(int c, char **v)
{
	char s = c > 1 && !strcmp(v[1], "blank") ? TIOCL_BLANKSCREEN : TIOCL_UNBLANKSCREEN;

	return ioctl(open("/dev/tty0", O_RDWR), TIOCLINUX, &s) < 0;
}
EOF
${CC:-cc} -O2 -static -o "$W/root/bin/vtblank" "$W/vtblank.c"
cp "$(command -v "${BUSYBOX:-busybox}")" "$W/root/bin/busybox"
cp "$HERE/init" "$W/root/init"
chmod 755 "$W/root/init"
(cd "$W/root" && find . | cpio -o -H newc -R 0:0 2>/dev/null | gzip) > "$W/init.gz"
head -c 8000000 /dev/urandom > "$W/files/file"
rm -f "$W/disk.img"
mksquashfs "$W/files" "$W/disk.img" -noappend -quiet -no-progress -comp gzip > /dev/null
truncate -s 64M "$W/disk.img"

timeout 240 qemu-system-x86_64 -enable-kvm -cpu host -m 1024 -smp 2 -nodefaults -no-reboot -display none \
	-device bochs-display -serial "file:$W/log" -kernel "$O/arch/x86/boot/bzImage" -initrd "$W/init.gz" \
	-drive "file=$W/disk.img,if=none,id=d0,format=raw,readonly=on" -device ufs,id=ufs0 \
	-device ufs-lu,drive=d0,bus=ufs0,lun=0 \
	-append "console=tty0 console=ttyS0 consoleblank=0 loglevel=3 suspend.pm_test_delay=1 panic=5" || true

bad=0
got() { tr -d '\r' < "$W/log" | sed -n "s/^T $1 //p" | head -n 1; }
is() {
	v=$(got "$1")
	if [ "$v" = "$2" ]; then echo "ok $3"; else echo "not ok $3: '$v', not '$2'"; bad=$((bad + 1)); fi
}
is blanked Off "a blanked console turns the display off"
is resumed1 Off "it stays off through a resume"
is resumed2 Off "and through a second one"
is unblanked On "an unblank lights it"
is redrawn yes "and draws what was written meanwhile"
is resumedlit On "a lit display is lit again after a resume"
is bkops 0 "no request for background operations at a resume"
is cached 0 "a cached file is not read from the disk"
is sums equal "the file reads the same after the caches are dropped"
v=$(got dropped)
if [ "${v:-0}" -ge 15000 ]; then echo "ok it comes from the disk then ($v sectors)"
else echo "not ok it comes from the disk then: '$v' sectors, 15625 expected"; bad=$((bad + 1)); fi
is suspends 3 "three suspends"
is bugs 0 "no kernel warning"
echo "# $bad failed"
[ "$bad" = 0 ]
