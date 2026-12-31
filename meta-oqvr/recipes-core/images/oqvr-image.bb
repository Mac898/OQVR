# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Release root image (rootfs.sqfs): the read-only root stage 1 mounts and switch_roots into"
LICENSE = "GPL-3.0-or-later"

inherit core-image

# systemd as PID 1 (stage 2 after switch_root) with the stage-2 units and programs (oqvr-units, oqvr-system); SSH; D-Bus; BlueZ and PipeWire, started by oqvr-bt;
# the kernel's module tree (from the deployed modules tarball, below). The tools a shell needs to look at the
# headset (systemd-analyze: the boot's timings); none that writes hardware state (OQVR_STRIP). The system menu's
# release check (oqvr-update: curl and the CA certificates). Wi-Fi's country: iw sets it, and with the regulatory
# database (signed, checked by the kernel) cfg80211 takes the request at once instead of after its CRDA timeouts.
IMAGE_INSTALL = " \
    packagegroup-core-boot \
    oqvr-units \
    oqvr-system \
    oqvr-ssh \
    opkg \
    packagegroup-oqvr-programs-base \
    dbus \
    bluez5 \
    bluez5-btmgmt \
    pipewire \
    pipewire-spa-plugins-bluez5 \
    pipewire-tools \
    wireplumber \
    oqvr-speaker \
    wpa-supplicant \
    openssl-ossl-module-legacy \
    networkmanager-daemon \
    networkmanager-wifi \
    networkmanager-nmcli \
    iw \
    wireless-regdb-static \
    python3-core \
    python3-json \
    e2fsprogs-mke2fs \
    e2fsprogs-e2fsck \
    cryptsetup \
    util-linux-dmesg \
    util-linux-taskset \
    util-linux-chrt \
    util-linux-findmnt \
    util-linux-lsblk \
    systemd-analyze \
    dtc \
    iproute2 \
    strace \
    evtest \
    usbutils \
    alsa-utils-amixer \
    oqvr-ctrllink \
    oqvr-cam \
    oqvr-lobby-units \
    oqvr-update \
    oqvr-usb \
"
# The programs (Monado, WiVRn, the lobby, WayVR with OQVR_WAYVR = "1", the default, and Steam Link with
# OQVR_STEAMLINK = "1") are not installed here: the image has their packages, below, and what those need of it.
# The games image's launcher (OQVR_GAMES = "1", default off): oqvr-games, its units and user. The games image itself
# (oqvr-games-image) stays outside the root image, on the app's read-write volume.
IMAGE_INSTALL:append = "${@' oqvr-games' if d.getVar('OQVR_GAMES') == '1' else ''}"
# The decoder and GPU test tools (oqvr-vdec, oqvr-gpu) are deployed (oqvr-vdec for its test bundle, oqvr-gpu for
# the host to serve), not installed: the release root has no test tools.

SYSTEMD_DEFAULT_TARGET = "oqvr-stage2.target"
IMAGE_FEATURES = ""
IMAGE_LINGUAS = ""
IMAGE_FSTYPES = "squashfs"
# No password login at all (every account locked); a root password reaches the
# headset as a hash at run time.
inherit extrausers
EXTRA_USERS_PARAMS = "usermod -p '*' root;"

# The kernel's module tree: the release's modules tarball as deployed (the same files stage 1 checks the boot set of).
do_rootfs[depends] += "virtual/kernel:do_deploy"
# The tarball's paths start with lib/; with usrmerge /lib is the usr/lib link, which tar must keep (it would otherwise
# replace the link with a directory of its own and leave a second module tree beside ${nonarch_base_libdir}/modules).
install_module_tree() {
	tar -xzf ${DEPLOY_DIR_IMAGE}/linux-oqvr/modules-quest2.tar.gz -C ${IMAGE_ROOTFS} --no-same-owner --keep-directory-symlink
	[ "$(readlink ${IMAGE_ROOTFS}/lib)" = "usr/lib" ] || bbfatal "/lib is not the usr/lib link after the module tree"
	ls -d ${IMAGE_ROOTFS}${nonarch_base_libdir}/modules/*/kernel > /dev/null || bbfatal "no module tree unpacked"
}
ROOTFS_POSTPROCESS_COMMAND += "install_module_tree;"
# The module tree's firmware/ stays an empty mount point: firmware is the headset's own, stage 1 puts it in RAM there.
remove_module_firmware() {
	for d in ${IMAGE_ROOTFS}${nonarch_base_libdir}/modules/*/; do
		[ -d "$d" ] || continue
		if [ -d "$d/firmware" ]; then
			find "$d/firmware" -mindepth 1 -delete
		else
			install -d "$d/firmware"
		fi
	done
}
ROOTFS_POSTPROCESS_COMMAND += "remove_module_firmware;"

# The read-write volume's ext4: e2fsprogs' mke2fs and e2fsck move to /usr/libexec/oqvr-rwvol (root only, not on
# PATH), where only oqvr-rwvol runs them, always on the volume's own device; OQVR_STRIP then removes every other copy.
rwvol_tools() {
	lx=${IMAGE_ROOTFS}/usr/libexec/oqvr-rwvol
	install -d -m 0700 $lx
	for t in mke2fs e2fsck; do
		src=
		for d in usr/sbin sbin; do
			f=${IMAGE_ROOTFS}/$d/$t
			# An alternatives link points into the image (absolute), not the build host.
			if [ -L $f ]; then
				l=$(readlink $f)
				case $l in /*) f=${IMAGE_ROOTFS}$l ;; *) f=${f%/*}/$l ;; esac
			fi
			if [ -f $f ] && [ ! -L $f ]; then
				src=$f
				break
			fi
		done
		[ -n "$src" ] || bbfatal "e2fsprogs has no $t"
		cp $src $lx/$t
		chmod 0700 $lx/$t
	done
}
ROOTFS_POSTPROCESS_COMMAND += "rwvol_tools;"

# The state partition's cryptsetup in the same way: in /usr/libexec/oqvr-state, where only oqvr-state runs it.
state_tools() {
	f=${IMAGE_ROOTFS}/usr/sbin/cryptsetup
	[ -f $f ] && [ ! -L $f ] || bbfatal "no cryptsetup"
	install -d -m 0700 ${IMAGE_ROOTFS}/usr/libexec/oqvr-state
	cp $f ${IMAGE_ROOTFS}/usr/libexec/oqvr-state/cryptsetup
	chmod 0700 ${IMAGE_ROOTFS}/usr/libexec/oqvr-state/cryptsetup
}
ROOTFS_POSTPROCESS_COMMAND += "state_tools;"

# Programs that can write hardware state are not shipped (BusyBox applet links included), as the image before:
# block devices and flash; I2C (PMIC, charger, fuel gauge) and PCI config writes; serial line tools (the display's
# backlight MCU is ttyHS13); watchdog openers; framebuffer modesets and display-driving Vulkan demos; RTC, suspend,
# memory offline, reset and root switching; Bluetooth tools that attach an HCI driver to any serial port or send
# other vendors' firmware and configuration commands. Not a guard on its own: the host's command filter is.
OQVR_STRIP = "mkfs mkfs.* mke2fs mke2fs.* mkswap mkdosfs fdisk sfdisk cfdisk gdisk sgdisk parted \
    partx partprobe addpart delpart resizepart blkdiscard blkzone blkpr wipefs \
    cryptsetup dmsetup dmstats tune2fs resize2fs fsck fsck.* e2fsck e2fsck.* hdparm losetup swapon swapoff swaplabel \
    blockdev fsfreeze fstrim shred eject raidautorun nbd-client \
    flash_erase flash_eraseall flashcp nandwrite nanddump mtd_debug ubiformat fastboot \
    i2cset i2ctransfer setpci pcilmr \
    setserial microcom ldattach slattach \
    watchdog wdctl \
    fbset fbsplash vkcube vkcubepp \
    rtcwake hwclock chmem ctrlaltdel switch_root pivot_root \
    btattach hciattach bluemoon hex2hcd bccmd"
strip_hw_tools() {
	set -f
	pats="${OQVR_STRIP}"
	set +f
	: > ${WORKDIR}/oqvr-stripped.txt
	for d in bin sbin usr/bin usr/sbin; do
		for pat in $pats; do
			for f in ${IMAGE_ROOTFS}/$d/$pat; do
				[ -e "$f" ] || [ -L "$f" ] || continue
				rm -f "$f"
				echo "/$d/${f##*/}" >> ${WORKDIR}/oqvr-stripped.txt
			done
		done
	done
	install -d ${IMAGE_ROOTFS}${datadir}/oqvr
	install -m 0644 ${WORKDIR}/oqvr-stripped.txt ${IMAGE_ROOTFS}${datadir}/oqvr/stripped.txt
}
ROOTFS_POSTPROCESS_COMMAND += "strip_hw_tools;"

# The programs' packages (oqvr-shipped), which the headset installs into its folder /opt/oqvr at the first start of a
# release (oqvr-packages), and opkg's records of this image's own packages, for its second root `base` (rootfs/apps/opkg.conf):
# there each is installed and held, so that a program's dependencies are met, nothing replaces one, and an upgrade leaves
# them alone. Their file lists are empty: nothing goes into that root, and opkg wants to write a list again when two
# packages name a directory that it does not see, as in its sandbox's /var. At the end the packages are installed over
# those records as a trial, with the headset's configuration.
do_rootfs[depends] += "oqvr-shipped:do_deploy opkg-native:do_populate_sysroot"
OQVR_PACKAGES_DIR = "${nonarch_libdir}/oqvr/packages"
OQVR_BASE_RECORDS = "${IMAGE_ROOTFS}${OQVR_PACKAGES_DIR}/base/opt/oqvr/.opkg"
PSEUDO_INCLUDE_PATHS .= ",${WORKDIR}/programs-trial"
install_programs_packages() {
	p=${IMAGE_ROOTFS}${OQVR_PACKAGES_DIR}
	install -d $p ${OQVR_BASE_RECORDS}/info
	tar -xf ${DEPLOY_DIR_IMAGE}/oqvr-packages/oqvr-shipped.tar -C $p --strip-components=1 --no-same-owner
	sed 's/^Status: .* installed$/Status: install hold installed/' ${IMAGE_ROOTFS}${OPKGLIBDIR}/opkg/status > ${OQVR_BASE_RECORDS}/status
	grep -q '^Status: install hold installed$' ${OQVR_BASE_RECORDS}/status || bbfatal "no installed package in the image's opkg records"
	for f in ${IMAGE_ROOTFS}${OPKGLIBDIR}/opkg/info/*.list; do : > ${OQVR_BASE_RECORDS}/info/${f##*/}; done
	chmod 0644 ${OQVR_BASE_RECORDS}/status ${OQVR_BASE_RECORDS}/info/*
	cp ${OQVR_BASE_RECORDS}/status ${IMGDEPLOYDIR}/${IMAGE_BASENAME}-${MACHINE}.base-status

	t=${WORKDIR}/programs-trial
	rm -rf $t
	install -d $t/run $t/tmp $t${OQVR_PACKAGES_DIR} $t/opt/oqvr/.opkg/tmp
	cp -R $p/. $t${OQVR_PACKAGES_DIR}/
	# opkg puts every path under its offline root but the one for temporary files
	sed "s|file:///|file://$t/|; /^option tmp_dir /d" $p/opkg.conf | cat ${IMAGE_ROOTFS}${sysconfdir}/opkg/arch.conf - > $t/opkg.conf
	opkg --conf $t/opkg.conf --offline-root $t --tmp-dir $t/tmp update > $t/log 2>&1 &&
		opkg --conf $t/opkg.conf --offline-root $t --tmp-dir $t/tmp install $(cat $p/names) >> $t/log 2>&1 ||
		bbfatal "the programs' packages do not install over this image: $(tail -n 12 $t/log)"
	! grep -qi 'warning when extracting\|^error' $t/log || bbfatal "the programs' packages: $(grep -i 'warning\|error' $t/log | head -n 5)"
	# On the headset they are on a read-only file system, where a write is a failed installation
	diff -r ${OQVR_BASE_RECORDS}/info $t${OQVR_PACKAGES_DIR}/base/opt/oqvr/.opkg/info > $t/changed ||
		bbfatal "opkg writes the records of the image's own packages: $(head -n 5 $t/changed)"
	rm -rf $t
}
ROOTFS_POSTUNINSTALL_COMMAND += "install_programs_packages"

# Bluetooth and the sound server start from oqvr-bt.service and oqvr-sound.service, never by their own units: masked after the
# packages' own postinstalls have enabled them.
mask_bt_units() {
	for d in system user; do
		install -d ${IMAGE_ROOTFS}${sysconfdir}/systemd/$d
		for s in bluetooth.service pipewire.service pipewire.socket pipewire-pulse.service pipewire-pulse.socket \
			wireplumber.service; do
			ln -sf /dev/null ${IMAGE_ROOTFS}${sysconfdir}/systemd/$d/$s
		done
	done
}
ROOTFS_POSTPROCESS_COMMAND += "mask_bt_units;"
