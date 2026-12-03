# Wi-Fi and Bluetooth (QCA6390)

**Wi-Fi: works.** The chip is brought up through `ath11k_pci` on PCIe0, associates with a WPA2-PSK access point
on 5 GHz, takes a DHCP lease and carries IP traffic. It can be powered down and up again. The modules are
loaded after the kernel has started; nothing probes during kernel start. **Bluetooth: not enabled** (the kernel has no Bluetooth stack and
`BT_EN` stays low).

Key-only SSH over this link and its firewall are in `userspace/ssh/README.md`.

## Hardware

- The combined Wi-Fi/Bluetooth chip is a **Qualcomm QCA6390**. Evidence in the downstream sources: DT node
  `qcom,cnss-qca6390@b0000000`, `CONFIG_CNSS_QCA6390=y`, Bluetooth SLIMbus codec `qca6390`. (confirmed)
- It sits on PCIe root complex 0 (`qcom,pcie@1c00000`). The project DTS caps the link at Gen2 x1 (5 GT/s), the
  rate the downstream kernel trains; the endpoint is `0000:01:00.0` `[17cb:1101]` behind a root port
  `[17cb:010b]`. (observed)
- GPIOs: PERST gpio79, CLKREQ gpio80, WAKE gpio81. Chip enables: `WLAN_EN` gpio20, `BT_EN` gpio21. An
  antenna-switch control line on gpio124 has no mainline consumer; its effect is unknown.
- Power: the DTS describes the chip as a `qcom,qca6390-pmu` power sequencer fed from four rails, at the
  nearest regulator step at or above what the downstream driver requests:

  | Chip rail | Regulator | Project DTS | Downstream request |
  |---|---|---|---|
  | IO | pm8150_s4 (smpa4) | 1.8 V | 1.8 V |
  | AON, DIG, PMU, RFA 0.95 V | pm8150_s6 (smpa6) | 0.952 V | 0.95 V |
  | RFA1, PCIe 1.9 V | pm8150_s5 (smpa5) | 1.904 V | 1.9 V |
  | RFA2, PCIe 1.3 V | pm8150a_s8 (smpc8) | 1.352 V | 1.35 V |

  The PCIe PHY uses pm8150_l5 (0.88 V) and pm8150_l9 (which is 1.2 V despite the name). The sequencer's own
  LDO outputs are not configured by Linux. Downstream power-up order: io, aon, dig, rfa1, rfa2, `BT_EN` on,
  `WLAN_EN` asserted, then link training after about 60 ms. (confirmed)
- DMA: PCIe stream IDs are 0x1c00 (root port) and 0x1c01 (the QCA6390), both behind the apps SMMU
  (`iommu-map` in the DT, which also programs the controller's BDF-to-SID table). Both take over their
  inherited entries onto new context banks ([smmu.md](smmu.md)).
- Thermal: the chip has its own tsens zone (`wlan`), which counts towards the fan's temperature
  ([fan.md](fan.md)), and `ath11k` reports its own temperature (39 C once associated). (observed)
- The Bluetooth HCI transport is probably the 4-wire GENI UART on gpio16-19 (inferred from downstream pin
  names); the Bluetooth audio path goes through SLIMbus. The UART on gpio14/15 belongs to the display
  backlight MCU, not to Bluetooth.

## Driver and firmware

- `ath11k_pci` supports QCA6390 (`pci17cb,1101`, hardware "qca6390 hw2.0"). The DT carries the root port's
  `wifi@0` node with the sequencer's supplies, and the series adds three patches
  (`kernel/patches/0015-*` to `0017-*`):
  - `ath11k` sends the pdev suspend before the firmware mode-off request on QCA6390. Without it the firmware
    crashes (`MHI_CB_EE_RDDM`) about 2.5 s after the request at every removal.
  - the pwrctrl core gets host callbacks to park the link before the chip loses power and to release it after
    power returns;
  - `pcie-qcom` implements them for SM8250: it puts the endpoint in D3hot, sends PME_Turn_Off, asserts PERST#
    and resets the core, then trains the link again once the rails are up. Without the park the Root Port sees a
    Surprise Down when the rails drop and the endpoint is not found again.
- The kernel parks the link only when no driver is bound to the chip. The clean unload is `ath11k_pci` first,
  then `pci_pwrctrl_pwrseq`; the reverse cuts the rails under a live link. After a park there are no SMMU
  faults from the root port's stream. (observed)
- **Firmware comes from your own headset.** ath11k looks for `ath11k/QCA6390/hw2.0/amss.bin`, `m3.bin` and
  board data (`board.bin`, read after `board-2.bin`). On the headset the files are named `amss20.bin`,
  `m3.bin` and `bdwlan.elf`. The chip reports board id 0xff, and `bdwlan.elf` installed as `board.bin` is
  accepted. (observed) Leave out `board-2.bin`, which ath11k would read first, and `regdb.bin`, which this
  chip never requests. The `linux-firmware` copies of `amss.bin` and `m3.bin` are untested. None of these files is shipped here; `userspace/ssh/README.md` says where to read them from.
- The host-side `ath11k` path only loads RAM images (MHI/BHI download, QMI messages); no write path to the
  chip's non-volatile memory was found in the driver (strong, source reading only). Bluetooth through
  `hci_qca` downloads a rampatch/NVM over UART, which writes the chip's NVM and is outside this project's
  scope: see [../safety.md](../safety.md).

## Known limit

Seen once: the PCIe window was not assigned to the endpoint (`BAR 0 ... can't assign; no space`).
`ath11k_pci` then failed with `-22` and no `wlan0` appeared. The next boot of the same kernel worked.
(observed)

## Not known

- Which UART carries Bluetooth HCI.
- What the antenna-switch line does.
