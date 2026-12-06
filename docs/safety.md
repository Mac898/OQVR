# Risky areas

This project runs experimental kernels on a consumer headset with a lithium-ion battery, firmware that cannot
be restored from here, and no serial console. Most failures end in a reset. The areas below can do lasting
damage or are otherwise worth knowing about. How you use the project and your device is up to you; the
software is provided under its open-source licences ([README](../README.md#licence)) with no warranty.

- **Device storage (UFS, SD).** The UFS controller is enabled, read-only: the host driver
  (`SCSI_UFSHCD_READ_ONLY`, `kernel/patches/0056-*`) sends the device only reading commands, refuses every
  other SCSI command, raw UPIU and RPMB request, writes no device setting except `fDeviceInit`, and exposes
  logical unit 0 and the device well-known unit only. Logical unit 0 is write protected for the disk driver.
  The SD controller (`sdhc_2`) is disabled. A write to the storage can leave the headset unable to boot
  Android, and there is no recovery path from here. A kernel built without that option has none of these
  limits, and the initramfs and stage-2 rootfs leave out the common tools that would write storage
  ([initramfs.md](initramfs.md), [rootfs.md](rootfs.md)).
- **Userdata keys.** The loader can leave file-encryption keys in a reserved RAM page. The kernel's handoff
  consumer (`kernel/patches/0058-*`) copies them, zeroes the page at boot, refuses unless the userdata
  partition is read-only, and wipes every copy after the read-only dm-crypt devices are set up. Until then
  the keys are in RAM. See [hardware/storage.md](hardware/storage.md).
- **MCU and radio firmware.** The syncboss nRF52832 (IMU, controller radio, camera control) can be erased and
  rewritten over SWD by the downstream driver (a sysfs `update_firmware` write). The display backlight MCU
  (`oculus,blu`, UART `ttyHS13`) has its own flash driver. A bad flash can permanently lose the IMU, the
  cameras, the controllers or the backlight. Bluetooth is not enabled in this release. When it is, note that
  the QCA6390's Bluetooth core boots from ROM: `hci_qca` sends it a RAM patch and a configuration file (named
  "NVM", but a host file) over the UART at every power-up, and both are lost when `BT_EN` goes low; neither
  is written to the chip's one-time-programmable memory. The persistent risk is a vendor command that
  programs that memory: the planned driver sends only the commands bring-up uses and drops every other
  vendor command. The syncboss driver here has no
  SWD path. It passes userspace only a fixed list of commands and checks every field of each
  ([hardware/syncboss.md](hardware/syncboss.md)). The DT leaves the MCU's log UART transmit pin disabled,
  because the MCU accepts commands on that line. Bluetooth is not built and `BT_EN` stays low.
- **Charger and fuel gauge.** The charger PMIC (PM8150B) has no mainline driver. The only battery
  access besides the charger reader is the bq27z561 gauge, which has no write path as long as its node has no
  `monitored-battery` property ([hardware/battery-gauge.md](hardware/battery-gauge.md)). The charger reader
  (`kernel/patches/0055-*`) writes three volatile charger registers at most
  ([hardware/power-thermal.md](hardware/power-thermal.md)). Wrong charger or gauge settings on a lithium-ion
  cell can damage the battery.
- **Charging while Linux runs.** With the cable in, Linux charges the battery at up to 0.5 A. The shipped DTS
  sets `oculus,charging-keepalive`: the kernel pets the charger watchdog Android armed every 30 s and caps the
  fast-charge current. It stops charging until the next boot if the battery leaves 10..52 C, exceeds 4.40 V or
  the gauge cannot be read. Nothing else in the charging path is touched. The float voltage, input limits and
  JEITA settings stay as Android left them. Without the property, or if those settings are not as expected,
  the watchdog bites, charging stops and the battery only discharges until the headset is back in Android.
- **Battery drain.** 0.5 A is less than the headset draws under load, so the battery can drain with the cable
  in. With no cable it only discharges.
- **Untethered running.** The init's monitor runs on the headset, needs no host and only reads. It stops the
  client when the battery reaches 58 C (it logs a warning at 53 C). It returns the headset to Android through the warm reset on any of
  these (the full table, with the reason for each rule, is in [initramfs.md](initramfs.md)):
  - the battery below 25 % or above 59 C on three reads in a row
  - a thermal zone that stays at its hard level after the client has stopped
  - no battery or temperature reading
  - charging outside the driver's guard
  - a fuel-gauge write attempt
  - a panel supply fault
  - a kernel Oops

  The host dead-man is a separate, opt-in timer (`oqvr_boot_deadman=SECONDS` on the command line). Without it a
  missing host resets nothing. If the warm return fails, the init falls back to a watchdog reset, which is a
  cold one.
- **Regulator voltages and panel power sequences.** Rail voltages and ranges, clock rates, pin configuration
  and the panel's power-on and power-off order can damage the panel or the SoC if they are wrong. The values in
  the device tree come from the downstream sources
  ([hardware/display.md](hardware/display.md)). The LCDB driver only switches the panel's
  bias rails and never sets their voltage.
- **Secure and unowned memory.** Reading secure or arbitrary IOMMU-mapped memory (`/dev/mem`, `phys_to_virt`
  on addresses from secure or unknown IOMMU domains) hangs the system and reboots the device. The same goes
  for the pin-control debugfs files (`pinconf-pins`, `pinconf-groups`), which read registers without checking
  ownership, and for GPIO pins that firmware owns, so the device tree reserves GPIOs by default. The qfprom
  fuse window is not exposed through nvmem sysfs for the same reason.
- **SMMU state.** The apps SMMU still holds Android's configuration after the jump. Writing its global
  registers, resetting it or attaching the storage controllers breaks live masters and can break storage
  ([hardware/smmu.md](hardware/smmu.md)).
- **Wi-Fi power.** The kernel parks the PCIe link before the QCA6390 loses power only if no driver is bound to
  the chip. Unloading `pci_pwrctrl_pwrseq` while `ath11k_pci` is bound cuts the rails under a live link, which
  goes down and does not train again. The module order is in [hardware/wifi.md](hardware/wifi.md).
- **Reboot reasons and download mode.** `reboot bootloader/recovery/edl`, secure-monitor download-mode writes
  and PMIC reboot-reason writes can land the device in fastboot or EDL. The kernel's SCM driver skips its
  download-mode write and the warm-reset driver sets no reboot reason ([booting.md](booting.md)). `reboot`,
  `poweroff` and sysrq-`b` also do not return to Android on this platform; the warm-reset driver does.
- **The telnet shell is unauthenticated root.** On a launch from the Android app it is off unless the app's "USB
  debug shell on Linux" option is on. When on, the initramfs serves a root shell at `10.42.0.2:23` with no
  password and no encryption, bound to the USB link address only (`telnetd -b 10.42.0.2:23`), so a Wi-Fi
  interface brought up later does not expose it. Anyone who can reach the USB link has full control of the
  device.
- **SSH over Wi-Fi is root.** `userspace/ssh` runs a key-only dropbear on `wlan0` behind an ingress filter. The
  filter admits new SSH connections from the headset's own Wi-Fi subnet and from any extra private subnets you
  list, plus multicast DNS answers from the same addresses to the mDNS group (server discovery), and drops
  everything else, including the telnet port. Without the filter loaded the interface is open.
- **Host-tool filters are not a sandbox.** The deny-list in `tools/dev` and the applets omitted from the
  initramfs catch slips; they cannot see through `eval` or assembled command names.
