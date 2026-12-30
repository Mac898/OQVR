# Risky areas

This project runs experimental kernels on a headset with a lithium-ion battery, firmware that cannot be restored from
here, and no serial console. Most failures end in a reset. The areas below can do lasting damage. How you use the project
and your device is up to you. The software comes under its open-source licences ([README](../README.md#licence)) with no
warranty.

## Things that can break the headset for good

- **Internal storage.** A wrong write can leave the headset unable to boot Android, and nothing here can repair that. The
  release's kernel refuses every write except to the blocks of the read-write volume
  ([how](hardware/storage.md)). A kernel built without `CONFIG_SCSI_UFSHCD_READ_ONLY` has no such protection.
- **Microcontroller firmware.** A bad flash loses the IMU, cameras and controllers (syncboss, nRF52832) or the backlight
  (`oculus,blu`). Downstream's drivers can flash both, through `update_firmware` files. The drivers here cannot, and
  pass only a fixed list of commands. Both chips take commands on their serial lines, so leave those alone
  ([syncboss](hardware/syncboss.md)).
- **Radio firmware.** A vendor command can program the QCA6390's one-time memory. The Bluetooth driver drops every vendor
  command it does not need. The firmware it does send goes into RAM only ([Wi-Fi and Bluetooth](hardware/wifi.md)).
- **Charger and fuel gauge.** Wrong settings can damage the battery ([below](#the-battery)).
- **Voltages and panel power.** Wrong voltages, clocks, pins or power order can damage the panel or the SoC. Take them only
  from the downstream sources ([display](hardware/display.md)).
- **Reboot reasons.** `reboot bootloader`, `recovery` or `edl` and writes of the PMIC's reboot reason can strand the
  headset in fastboot or EDL. Nothing here writes one.

## The battery

- With the cable in, Linux charges at up to 0.5 A to 4.10 V. That is less than the headset uses under load, so **the
  battery can drain with the cable in**. Above 4.10 V it always drains.
- Charging pauses outside 10 to 45 C, and stops when the voltage, the gauge or the charger's settings are wrong
  ([limits](hardware/power-thermal.md#charger)). The headset shows a warning.
- If Linux hangs, the charger's own watchdog switches charging off. A kernel without the charger driver's
  `oculus,charging-keepalive` stops charging the same way.
- Of the four device tree properties that raise the limits, only the one for 0.70 A has run on a headset, for half an hour.
  The others have never run.
- A monitor on the headset ends the session when the battery is hot or low, on three readings in a row
  ([limits](user-guide.md#battery-and-heat)). It also returns to Android if the readings fail, a zone of the chip stays
  too hot or reaches 115 C, charging leaves its limits, the panel's supply fails or the kernel reports an Oops.
  If the return itself fails, a watchdog resets the headset.

## Things that hang or reset the headset

- Reading secure memory: `/dev/mem`, or `phys_to_virt` on addresses from secure or unknown IOMMU domains.
- The pin controller's debugfs files (`pinconf-pins`, `pinconf-groups`), and GPIOs that firmware owns. The device tree
  reserves all GPIOs that nothing uses.
- Resetting the apps SMMU, or attaching the storage controllers to it. This can break storage too
  ([SMMU](hardware/smmu.md)).
- Unloading `pci_pwrctrl_pwrseq` before `ath11k_pci` ([order](../userspace/ssh/README.md#order-and-teardown)).
- `reboot`, `halt` and sysrq-`b`: the headset stays dark until a long press of the power button
  ([returning](booting.md#returning-to-android)).

## Your data

- **The read-write volume** is one file in Android's storage, which every launch needs. A crash or a power loss while Linux
  writes can cost its contents, nothing else. It has run in short sessions on one headset, with up to 10 GiB
  ([what was tested](hardware/storage.md#what-was-tested)).
- **Storage keys.** The loader leaves the keys of the app's own files in reserved RAM. The kernel wipes them early in the
  boot.
- **The headset's calibration and the controllers' serial numbers** identify it. Don't publish them.

## Who can reach the headset

### The USB shell is root without a password

Anyone who can reach the USB link has full control while the shell runs, without a password or encryption. On a launch from
the app it is off unless "USB debug shell" is on. The shell and the headset's filter both accept only the PC's own address,
10.42.0.1, and nothing from Wi-Fi. Don't bridge or route the USB interface to a network. Virtual machines that share the
PC's address need [a rule on the PC](../userspace/ssh/README.md#machines-behind-the-pc).

### SSH over Wi-Fi is root

It takes your key, or the root password if you set one, from the local network and the subnets you add. Everything else on
Wi-Fi is dropped, and without the filter Wi-Fi stays off. Programs on the headset cannot connect to it ([who can get
in](../userspace/ssh/README.md#who-can-get-in)).

### Streaming trusts the network

Stream only on a network you trust: WiVRn does not check the PC, and Steam Link's
[open mode](../userspace/steamlink/README.md#steam-link) is not encrypted.

### Tool filters are not a sandbox

The denylist in `tools/dev` and the commands left out of the images catch accidents. The denylist misses many ways to write
the same command, so send only lines that are safe without it ([tools/](../tools/README.md#dev)).
