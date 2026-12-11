# Wi-Fi and Bluetooth (QCA6390)

**Wi-Fi works.** `ath11k_pci` brings the chip up on PCIe0. It associates with a WPA2-PSK access point on 5 GHz,
takes a DHCP lease and carries IP traffic. It can be powered down and up again. The modules are loaded after the
kernel has started, so nothing probes during kernel start. **Bluetooth is not enabled.** The default kernel has
no Bluetooth stack and `BT_EN` stays low. The device tree describes the Bluetooth core, and
`kernel/patches/0100-*` to `0102-*` hold the rest, below.

Key-only SSH over this link and its firewall are in `userspace/ssh/README.md`.

## Hardware

- The combined Wi-Fi and Bluetooth chip is a Qualcomm QCA6390. The downstream sources name it in the DT node
  `qcom,cnss-qca6390@b0000000`, in `CONFIG_CNSS_QCA6390=y` and in the Bluetooth SLIMbus codec `qca6390`.
  (confirmed)
- It sits on PCIe root complex 0 (`qcom,pcie@1c00000`). The project DTS caps the link at Gen2 x1 (5 GT/s), the
  rate the downstream kernel trains. The endpoint is `0000:01:00.0` `[17cb:1101]` behind a root port
  `[17cb:010b]`. (observed)
- GPIOs: PERST gpio79, CLKREQ gpio80, WAKE gpio81. Chip enables: `WLAN_EN` gpio20, `BT_EN` gpio21. An
  antenna-switch control line on gpio124 has no mainline consumer, and its effect is unknown.
- Power: the DTS describes the chip as a `qcom,qca6390-pmu` power sequencer fed from four rails, each at the
  nearest regulator step at or above what the downstream driver requests:

  | Chip rail | Regulator | Project DTS | Downstream request |
  |---|---|---|---|
  | IO | pm8150_s4 (smpa4) | 1.8 V | 1.8 V |
  | AON, DIG, PMU, RFA 0.95 V | pm8150_s6 (smpa6) | 0.952 V | 0.95 V |
  | RFA1, PCIe 1.9 V | pm8150_s5 (smpa5) | 1.904 V | 1.9 V |
  | RFA2, PCIe 1.3 V | pm8150a_s8 (smpc8) | 1.352 V | 1.35 V |

  The PCIe PHY uses pm8150_l5 (0.88 V) and pm8150_l9 (1.2 V despite the name). Linux does not configure the
  sequencer's own LDO outputs. Downstream power-up order: io, aon, dig, rfa1, rfa2, `BT_EN` on, `WLAN_EN`
  asserted, then link training after about 60 ms. (confirmed)
- DMA: the PCIe stream IDs are 0x1c00 (root port) and 0x1c01 (the QCA6390), both behind the apps SMMU. The DT's
  `iommu-map` also programs the controller's BDF-to-SID table. Both streams take over their inherited entries onto
  new context banks ([smmu.md](smmu.md)).
- Thermal: the chip has its own tsens zone (`wlan`), which counts towards the fan's temperature
  ([fan.md](fan.md)). `ath11k` reports the chip's own temperature (39 C once associated). (observed)
- The Bluetooth HCI transport is probably the 4-wire GENI UART on gpio16-19 (inferred from downstream pin names). The
  DTS describes the core there as a `qcom,qca6390-bt` child of `uart6`, fed from the power sequencer's LDO outputs, so
  `BT_EN` rises after the shared rails (`kernel/patches/0099-*`). No new regulator, voltage or clock.
  The Bluetooth audio path goes through SLIMbus. The UART on gpio14/15 belongs to the display backlight MCU, not to
  Bluetooth.

## Driver and firmware

`ath11k_pci` supports QCA6390 (`pci17cb,1101`, hardware "qca6390 hw2.0"). The DT carries the root port's `wifi@0`
node with the sequencer's supplies. Three patches (`kernel/patches/0016-*` to `0018-*`) make power cycling work:

- `ath11k` sends the pdev suspend before the firmware mode-off request on QCA6390. Without it the firmware crashes
  (`MHI_CB_EE_RDDM`) about 2.5 s after the request at every removal.
- The pwrctrl core gets host callbacks to park the link before the chip loses power and to release it after power
  returns.
- `pcie-qcom` implements them for SM8250. It puts the endpoint in D3hot, sends PME_Turn_Off, asserts PERST# and
  resets the core, then trains the link again once the rails are up. Without the park the root port sees a
  Surprise Down when the rails drop, and the endpoint is not found again.

The kernel parks the link only when no driver is bound to the chip. The clean unload is `ath11k_pci` first, then
`pci_pwrctrl_pwrseq`. The reverse order cuts the rails under a live link. After a park there are no SMMU faults
from the root port's stream. (observed)

The firmware comes from your own headset. None of it is shipped here, and `userspace/ssh/README.md` says where to
read it from.

- ath11k looks for `ath11k/QCA6390/hw2.0/amss.bin`, `m3.bin` and board data (`board.bin`, read after
  `board-2.bin`).
- On the headset the files are named `amss20.bin`, `m3.bin` and `bdwlan.elf`. The chip reports board id 0xff, and
  `bdwlan.elf` installed as `board.bin` is accepted. (observed)
- Leave out `board-2.bin`, which ath11k would read first, and `regdb.bin`, which this chip never requests.
- The `linux-firmware` copies of `amss.bin` and `m3.bin` are untested.

The host-side `ath11k` path only loads RAM images (MHI/BHI download, QMI messages). The driver has no write path
to the chip's non-volatile memory. (strong) What `hci_qca` sends for Bluetooth is in
[Bluetooth driver state](#bluetooth-driver-state).

## Bluetooth driver state

Not probed on the headset yet. The pieces in the series:

- `quest2-bt.config` (`kernel/patches/0100-*`): Bluetooth as modules, the serdev HCI UART with the Qualcomm protocol
  only. It is not part of the default build.
- `hci_qca` passes only the vendor commands it sends itself: EDL version request and SoC reset, the EDL patch and NVM
  download while setup runs, the baud rate change, disable logging, set BD address and pre-shutdown. Every other
  vendor command, from a raw or user HCI socket too, is dropped with a rate-limited warning
  (`kernel/patches/0101-*`).
- `query_only=1` (off by default): setup powers the SoC through its sequencer, reads the SoC version at the initial
  speed, logs it, powers the SoC down and fails setup. Nothing is downloaded, and the version request is the only
  HCI command passed (`kernel/patches/0102-*`).

## Known limit

Seen once: the PCIe window was not assigned to the endpoint (`BAR 0 ... can't assign; no space`). `ath11k_pci`
then failed with `-22` and no `wlan0` appeared. The next boot of the same kernel worked. (observed)

## Not known

- Whether the Bluetooth core answers on that UART.
- What the antenna-switch line does.
