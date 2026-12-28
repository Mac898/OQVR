#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC [WORKDIR]: in a virtual machine (QEMU, x86, KVM, lockdep), lets an endpoint get power and be found by a
# rescan while pci_host_probe() still works on its host bridge, which exists in software only (host.c). KSRC is a tree
# with the series and patches-debug/fault-pci-rescan.patch applied, which holds the assignment open for the rescan.
# Checks that the endpoint has its memory window and can be enabled, that a failed scan leaves the rescan lock free,
# and that lockdep has nothing to say. Without the lock over the assignment the endpoint has no window.
# Needs qemu-system-x86_64, /dev/kvm and a static busybox. Exits non-zero on any failure. WORKDIR keeps the build
# (default: a temporary directory).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
KSRC=$(cd "${1:?usage: run.sh KSRC [WORKDIR]}" && pwd)
if [ -n "${2:-}" ]; then mkdir -p "$2"; W=$(cd "$2" && pwd); else W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; fi
O=$W/obj
mkdir -p "$O" "$W/mod" "$W/root/bin" "$W/root/proc" "$W/root/dev"
export LC_ALL=C
unset ARCH CROSS_COMPILE
make -s -C "$KSRC" O="$O" x86_64_defconfig
"$KSRC/scripts/config" --file "$O/.config" -d DRM -d SOUND -d NET -d USB_SUPPORT -d ATA -d SCSI -d EXT4_FS \
	-d NFS_FS -d SECURITY -d PCIEPORTBUS -d DEBUG_INFO -d UNWINDER_ORC -e UNWINDER_FRAME_POINTER \
	-e MODULES -e DEVTMPFS -e PROVE_LOCKING -e DEBUG_ATOMIC_SLEEP -e DEBUG_LIST
make -s -C "$KSRC" O="$O" olddefconfig
nice make -s -C "$KSRC" O="$O" -j"${JOBS:-8}" bzImage modules_prepare
cp "$HERE/host.c" "$W/mod/"
echo "obj-m := host.o" > "$W/mod/Makefile"
nice make -s -C "$KSRC" O="$O" M="$W/mod" KBUILD_MODPOST_WARN=1 modules
cp "$W/mod/host.ko" "$W/root/"
cp "$(command -v "${BUSYBOX:-busybox}")" "$W/root/bin/busybox"
cat > "$W/root/init" <<'EOF'
#!/bin/busybox sh
/bin/busybox mount -t proc p /proc
/bin/busybox mount -t devtmpfs d /dev
case $(/bin/busybox cat /proc/cmdline) in *failscan*) a=failscan=1 ;; *) a= ;; esac
/bin/busybox insmod /host.ko $a
/bin/busybox echo "PCITEST lockdep $(/bin/busybox sed -n 's/^ debug_locks: *//p' /proc/lockdep_stats)" > /dev/kmsg
/bin/busybox echo "PCITEST end 0" > /dev/kmsg
/bin/busybox sleep 1
/bin/busybox poweroff -f
EOF
chmod 755 "$W/root/init"
(cd "$W/root" && find . | cpio -o -H newc -R 0:0 2>/dev/null | gzip) > "$W/init.gz"
vm() {
	timeout 120 qemu-system-x86_64 -enable-kvm -cpu host -m 512 -smp 2 -nodefaults -no-reboot -display none \
		-serial "file:$W/$1.log" -kernel "$O/arch/x86/boot/bzImage" -initrd "$W/init.gz" \
		-append "console=ttyS0 panic=5 $1" || true
}
bad=0
is() {
	v=$(tr -d '\r' < "$W/$1.log" | sed -n "s/.*PCITEST $2 //p" | head -n 1)
	if [ "$v" = "$3" ]; then echo "ok $4"; else echo "not ok $4: '$v', not '$3'"; bad=$((bad + 1)); fi
}
vm race
is race probe 0 "the host bridge is probed"
is race endpoint found "the rescan finds the endpoint"
is race window yes "it has its memory window"
is race enable 0 "it can be enabled"
is race lockdep 1 "lockdep is on and has found nothing"
vm failscan
is failscan failedscan -17 "a second bridge on the same bus fails"
is failscan lockdep 1 "and leaves the rescan lock free"
is failscan end 0 "the machine ran to its end"
echo "# $bad failed"
[ "$bad" = 0 ]
