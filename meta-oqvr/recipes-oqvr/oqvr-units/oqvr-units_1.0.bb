# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "Stage 2 under systemd: the services' units, the watchdog, journal and thermal settings"
DESCRIPTION = "Units for every service the headset runs after switch_root (their programs: oqvr-system), PID 1's \
hardware watchdog settings, a RAM-only journal, the time servers and fallback DNS servers, the critical thermal \
trip's way out (the warm return) and the /tmp/oqvr link to the state stage 1 left in /run/oqvr."
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-3.0-or-later;md5=1c76c4cc354acaac30ed4d5eefea7245"

UNITS = "oqvr-stage2.target oqvr-return@.service oqvr-return-request.path oqvr-return-request.service \
    oqvr-monitor.service oqvr-klog.service oqvr-screen.service oqvr-deadman.service oqvr-led.service oqvr-usb-net.service \
    oqvr-telnet.service oqvr-sleepkey.service oqvr-modules@.service oqvr-bringup-done.service oqvr-tcal.service \
    oqvr-optics.service oqvr-ctrlcal.service oqvr-wifi.service oqvr-wifi-awake.service \
    oqvr-wifi-hold@.service oqvr-bt.service oqvr-bluetoothd.service oqvr-bt-watch.service oqvr-sound.service \
    oqvr-radios.service \
    oqvr-menud.service oqvr-client.service oqvr-volume.service oqvr-logsave.service oqvr-filter.service root-.ssh.mount \
    oqvr-apps.slice oqvr-packages.service oqvr-packages-up.service oqvr-packages-opkg.service \
    oqvr-packages-feed.service oqvr-packages-update@.service \
    oqvr-launch.socket oqvr-launch@.service oqvr-programs.service \
    oqvr-state.service oqvr-usb.service oqvr-settings.service oqvr-keep.path oqvr-keep.service oqvr-clock.path oqvr-clock.service"
# The module groups (cameras, wifi, decoder, audio, gpu) load side by side; a module two groups share is loaded once
# (oqvr-bringup). The orderings kept, GROUP:BEFORE (oqvr-modules@GROUP.service after oqvr-modules@BEFORE.service):
#   audio:decoder  the video core (venus) and the audio DSP both boot at their driver's probe through the secure
#                  world's image loader (PAS), and the kernel retries a busy secure-world call for a bounded time
#                  only: one boot after the other, as before.
# The GPU group needs only the display (stage 1); the client waits for the GPU group only (oqvr-client.service), the
# network for the decoder and audio groups (oqvr-wifi.service).
OQVR_GROUP_AFTER = "audio:decoder"
SRC_URI = "${@' '.join('file://' + u for u in d.getVar('UNITS').split())} \
    file://oqvr-watchdog.conf file://oqvr-journal.conf file://oqvr-thermal.conf file://oqvr-tmpfiles.conf \
    file://oqvr-memory.conf \
    file://oqvr-app-sandbox.conf \
    file://oqvr-networkmanager.conf file://oqvr-networkmanager-limits.conf file://oqvr-wpa-supplicant-limits.conf \
    file://oqvr-timesyncd.conf file://oqvr-resolved.conf file://oqvr-device-limits"
S = "${UNPACKDIR}"

inherit allarch useradd features_check
REQUIRED_DISTRO_FEATURES = "systemd"

# The users of programs that are not in the root image (oqvr-packages): no login, no password, in the group of the GPU's
# render node. oqvr-app: every program of other people's packages. wayvr: its group is what programs that open windows in
# WayVR have. steamvr: its home is in RAM.
USERADD_PACKAGES = "${PN}"
GROUPADD_PARAM:${PN} = "--system render; --system oqvr-decode"
USERADD_PARAM:${PN} = "--system --no-create-home --home-dir /run/user --shell /sbin/nologin \
    --user-group --groups render oqvr-app; \
    --system --no-create-home --home-dir /nonexistent --shell /sbin/nologin --user-group --groups render wayvr; \
    --system --no-create-home --home-dir /run/oqvr-steamvr --shell /sbin/nologin --user-group --groups render steamvr"

do_install() {
	u=${D}${systemd_system_unitdir}
	install -d $u
	for f in ${UNITS}; do
		install -m 0644 ${S}/$f $u/
	done
	for e in ${OQVR_GROUP_AFTER}; do
		install -d $u/oqvr-modules@${e%%:*}.service.d
		printf '[Unit]\nAfter=oqvr-modules@%s.service\n' ${e#*:} > $u/oqvr-modules@${e%%:*}.service.d/order.conf
	done
	install -D -m 0644 ${S}/oqvr-memory.conf $u/system.slice.d/50-oqvr-memory.conf
	# What a program of another package may do: a drop-in for every unit named oqvr-app-NAME.service.
	install -D -m 0644 ${S}/oqvr-app-sandbox.conf $u/oqvr-app-.service.d/50-sandbox.conf
	# NetworkManager and its wpa_supplicant: wlan0 only, quiet, limited (their units come with their packages).
	install -D -m 0644 ${S}/oqvr-networkmanager.conf ${D}${libdir}/NetworkManager/conf.d/50-oqvr.conf
	install -D -m 0644 ${S}/oqvr-networkmanager-limits.conf $u/NetworkManager.service.d/50-oqvr.conf
	install -D -m 0644 ${S}/oqvr-wpa-supplicant-limits.conf $u/wpa_supplicant.service.d/50-oqvr.conf
	# The mount point of root's SSH directory in RAM (root-.ssh.mount): the root image is read-only.
	install -d -m 0700 ${D}${ROOT_HOME}/.ssh
	install -d ${D}${systemd_unitdir}/system.conf.d ${D}${systemd_unitdir}/journald.conf.d
	install -m 0644 ${S}/oqvr-watchdog.conf ${D}${systemd_unitdir}/system.conf.d/50-oqvr-watchdog.conf
	install -m 0644 ${S}/oqvr-journal.conf ${D}${systemd_unitdir}/journald.conf.d/50-oqvr-journal.conf
	# The time servers and the fallback DNS servers (drop-ins in /etc or /run override them).
	install -D -m 0644 ${S}/oqvr-timesyncd.conf ${D}${systemd_unitdir}/timesyncd.conf.d/50-oqvr-ntp.conf
	install -D -m 0644 ${S}/oqvr-resolved.conf ${D}${systemd_unitdir}/resolved.conf.d/50-oqvr-dns.conf
	install -d ${D}${libdir}/sysctl.d ${D}${libdir}/tmpfiles.d
	install -m 0644 ${S}/oqvr-thermal.conf ${D}${libdir}/sysctl.d/50-oqvr-thermal.conf
	install -m 0644 ${S}/oqvr-tmpfiles.conf ${D}${libdir}/tmpfiles.d/oqvr.conf
	install -D -m 0755 ${S}/oqvr-device-limits ${D}${bindir}/oqvr-device-limits
	# No way out but the return: reboot, poweroff, halt and kexec leave through Android. (The image sets
	# default.target to oqvr-stage2.target: SYSTEMD_DEFAULT_TARGET.)
	install -d ${D}${sysconfdir}/systemd/system
	for t in reboot poweroff halt kexec ctrl-alt-del; do
		ln -sf /dev/null ${D}${sysconfdir}/systemd/system/$t.target
	done
	# The root is a read-only squashfs: there is nothing to remount.
	ln -sf /dev/null ${D}${sysconfdir}/systemd/system/systemd-remount-fs.service
	# Modules load from the plan only: no modules-load.d, no udev module autoload (its kmod rule).
	ln -sf /dev/null ${D}${sysconfdir}/systemd/system/systemd-modules-load.service
	# Nor fuse: nothing here uses it, and its control mount would load it (modprobe@fuse).
	for u in sys-fs-fuse-connections.mount modprobe@fuse.service; do
		ln -sf /dev/null ${D}${sysconfdir}/systemd/system/$u
	done
	install -d ${D}${sysconfdir}/udev/rules.d
	ln -sf /dev/null ${D}${sysconfdir}/udev/rules.d/80-drivers.rules
	# No partition discovery: nothing on the headset's storage is mounted or activated by GPT type.
	install -d ${D}${sysconfdir}/systemd/system-generators
	ln -sf /dev/null ${D}${sysconfdir}/systemd/system-generators/systemd-gpt-auto-generator
}
FILES:${PN} = "${systemd_system_unitdir} ${systemd_unitdir}/system.conf.d ${systemd_unitdir}/journald.conf.d \
    ${systemd_unitdir}/timesyncd.conf.d ${systemd_unitdir}/resolved.conf.d \
    ${sysconfdir}/systemd/system ${sysconfdir}/systemd/system-generators ${sysconfdir}/udev/rules.d \
    ${libdir}/sysctl.d ${libdir}/tmpfiles.d ${libdir}/NetworkManager ${ROOT_HOME}/.ssh ${bindir}/oqvr-device-limits"
RDEPENDS:${PN} = "systemd busybox"
