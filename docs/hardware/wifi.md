# Wi-Fi and Bluetooth (QCA6390)

**Wi-Fi works**: `ath11k_pci` joins a WPA2 network on 5 GHz, carries IP traffic and can be powered down and up again.
**Bluetooth is off until it is turned on in the app.** It has come up on a headset, and one gamepad was paired by
hand. The network filter and SSH are in [userspace/ssh/](../../userspace/ssh/README.md), Bluetooth's user side in
[rootfs/](../../rootfs/README.md#bluetooth).

## Hardware

- One Qualcomm QCA6390 does both. (confirmed)
- Wi-Fi sits on PCIe root complex 0 (`qcom,pcie@1c00000`), capped at Gen2 x1 as downstream trains it. The endpoint is
  `0000:01:00.0` `[17cb:1101]`. (observed)
- GPIOs: PERST 79, CLKREQ 80, WAKE 81, `WLAN_EN` 20, `BT_EN` 21. An antenna-switch line on GPIO 124 has no mainline
  driver, and its effect is unknown.
- Power, described in the DTS as a `qcom,qca6390-pmu` sequencer. Each rail is the nearest regulator step at or above the
  downstream request: (confirmed)

  | Chip rail | Regulator | Project DTS | Downstream request |
  |---|---|---|---|
  | IO | pm8150_s4 (smpa4) | 1.8 V | 1.8 V |
  | AON, DIG, PMU, RFA 0.95 V | pm8150_s6 (smpa6) | 0.952 V | 0.95 V |
  | RFA1, PCIe 1.9 V | pm8150_s5 (smpa5) | 1.904 V | 1.9 V |
  | RFA2, PCIe 1.3 V | pm8150a_s8 (smpc8) | 1.352 V | 1.35 V |

  The PCIe PHY uses pm8150_l5 (0.88 V) and pm8150_l9 (1.2 V). Downstream's order: io, aon, dig, rfa1, rfa2, `BT_EN`,
  `WLAN_EN`, then link training after about 60 ms.
- PCIe stream IDs are 0x1c00 (root port) and 0x1c01 (the chip), both behind the apps SMMU ([smmu.md](smmu.md)).
- Bluetooth's HCI is the 4-wire UART on GPIO 16-19 (`uart6`), its audio path SLIMbus. The UART on GPIO 14/15 belongs to
  the display backlight MCU, not to Bluetooth.
- The chip has its own thermal zone, `wlan`.

## Wi-Fi driver and firmware

Patches `0016` to `0018` make power cycling work: `ath11k` suspends the radio before it stops the firmware, and the PCIe
driver parks the link before the chip loses power.

**Unload `ath11k_pci` first, then `pci_pwrctrl_pwrseq`.** The other order cuts the rails under a live link
([teardown](../../userspace/ssh/README.md#order-and-teardown)).

The firmware comes from the user's own headset (Android's `/vendor/firmware_mnt/image/qca6390/`); the repository ships
none. In `ath11k/QCA6390/hw2.0/`:

| Driver's name | On the headset |
|---|---|
| `amss.bin` | `amss20.bin` |
| `m3.bin` | `m3.bin` |
| `board.bin` | `bdwlan.elf` |

Leave out `board-2.bin`, which the driver would read first. The `linux-firmware` copies are untested. The driver only
loads images into RAM and has no write path to the chip's permanent memory. (strong)

**Power saving.** By default the radio sleeps between beacons, which delays what a PC sends: TCP handshakes took 58 ms in
the median and up to 287 ms on an idle link. (observed) `initramfs/oqvr-wifi-ps` turns power saving off while a client
streams.

**Country.** The chip's firmware holds the rules for channels and power, not the kernel's database. A country from user
space reaches it only in a kernel with `CONFIG_ATH_REG_DYNAMIC_USER_REG_HINTS=y`. That option makes whoever builds the
kernel responsible for following local rules. Whether the firmware takes every country is unknown.

**Joining.** NetworkManager has `wlan0` and drives wpa_supplicant; `initramfs/oqvr-wifi.c` is its client for the menu and the
bring-up. WPA3, open and enterprise networks have not been joined on a headset yet. NetworkManager does not scan while
joined, because each scan takes the radio off the stream's channel.

**Known limit.** Once, the PCIe window was not assigned (`BAR 0 ... can't assign; no space`) and no `wlan0` appeared. The
next boot worked. (observed)

## Bluetooth driver

The chip reports product 0x10, SoC version 0x400a0200, ROM version 0x200. (confirmed) `quest2-bt.config` puts the
driver into every kernel build; nothing loads it until Bluetooth is turned on. The series adds these limits:

- Firmware is sent only if its sha256 is listed in `btqca.fw_sha256`. It goes into the chip's RAM and is gone after a
  power cycle. (observed)
- `hci_qca` passes only the vendor commands it needs and drops every other, from raw HCI sockets too.
- Every power-off holds `BT_EN` low for 100 ms, as the vendor's driver does.
- The chip's own store of link keys is never used, and a crash makes no memory dump, because it would hold keys.
- A failed controller restarts at most 3 times in 10 minutes.

`query_only=1` and `download_check=1` are test modes of `hci_uart` that read the chip's version and turn it off again.
