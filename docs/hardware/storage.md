# Internal storage (UFS)

**Read-only.** The UFS controller and its PHY are enabled and the disk appears, but the host driver never sends
a write to the device. The SD controller (`sdhc_2`) is disabled. The kernel has no ext4 or f2fs driver; the one consumer of the disk
is the userdata handoff described below.

## Hardware

- UFS host controller `ufshc@1d84000` with a QMP UFS PHY, in `sm8250.dtsi`. The project DTS supplies it as the
  downstream kernel does: VCC from pm8150_l17 (2.952 V, the top of the device's 2.504-2.952 V request), VCCQ
  from pm8150_l6 (1.2 V), VCCQ2 from pm8150_s4 (1.8 V), 800 mA each; the PHY from pm8150_l5 (0.88 V) and
  pm8150_l9 (1.2 V). The VCC and VCCQ rails are `regulator-always-on` so the device is never powered down
  without notice. (confirmed, DTS)
- The device reset line is gpio180 (the `ufs_reset` pin). The downstream kernel's shutdown leaves the device
  held in reset, so the host pulses the line at probe, before link startup, as the downstream kernel does at
  every boot. (confirmed, DTS)
- The controller's `iommus` property is deleted: its streams are programmed by the secure world, and the apps
  SMMU driver does not attach them ([smmu.md](smmu.md)).
- The device exposes one disk, `sda`, with nine partitions; the last is `userdata`. (observed)

## The read-only mode

`CONFIG_SCSI_UFSHCD_READ_ONLY` (`kernel/patches/0056-*`, set in `quest2.config`) changes the host driver so that
nothing it does can modify the device:

| Layer | Rule |
|---|---|
| SCSI commands | Only TEST UNIT READY, REQUEST SENSE, READ(6/10/16), INQUIRY, READ CAPACITY(10/16), MODE SENSE(10) and REPORT LUNS reach the device. Anything else (WRITE, UNMAP, FORMAT, SYNCHRONIZE CACHE, START STOP UNIT) completes with DATA PROTECT / WRITE PROTECTED sense. |
| Query requests | Reads, plus setting `fDeviceInit`, which initialisation requires. Raw UPIU and RPMB requests are refused. |
| Probe | No write of `bActiveICCLevel`, Write Booster, exception event control, background operation, timestamp or `bRefClkFreq` settings. |
| Power | Clock gating, clock scaling, auto-hibernate, auto background operations and runtime device power modes are off. Shutdown sends no START STOP UNIT. |
| Logical units | Only unit 0 and the UFS device well-known unit are added: no RPMB, boot or other units. Unit 0 carries the `no_write` flag, so `sd` reports the disk write protected and marks it read-only before it is added; partitions inherit that. |

Every refusal logs one rate-limited `read-only: refused ...` line. A write open fails with `EROFS`. (confirmed)

Observed with the shipped stack: the disk and all nine partitions are read-only, the write-protect state is
set, no command was refused and no error handler ran.

The UFS host modules (`ufshcd-core`, `ufshcd-pltfrm`, `ufs-qcom`, `phy-qcom-qmp-ufs`) are modules, listed in
`kernel/modules-allow.txt`; the read-only option is built into `ufshcd-core`.

## Userdata handoff

The loader can leave two reserved RAM regions for the kernel: a 4 KiB key page and a 1 MiB metadata region (a
manifest and, for up to four files, the inode number, size and the partition block map). Both carry a shared
random nonce and a CRC-32C. The reserved-memory nodes are in the DTS (`qkx,key-handoff`, `qkx,handoff-meta`).
What the loader does to fill them is in [loader/](../../loader/README.md) (`module/handoff.c`,
`module/qkx_handoff.h`).

The built-in consumer (`kernel/patches/0057-*`, `0058-*`, `CONFIG_QUEST2_HANDOFF`):

- copies the key page and zeroes it at boot, whether or not it holds keys;
- checks magic, version, CRC and nonce of both regions, that each file's extents cover it from block 0 with no
  hole and stay inside the partition, and that inode numbers are below 2^29;
- waits up to ten minutes for the `userdata` partition (by PARTUUID, start and size) and refuses unless it is
  read-only;
- for each file creates a read-only `dm-linear` device (`qkx-ct<N>`) that joins the file's blocks, and a
  read-only `dm-crypt` device over it (`qkx-apk<N>`: `aes-xts-plain64`, 4096-byte sectors, `iv_large_sectors`,
  `iv_offset` = (inode << 32) * 8), so each block gets the IV the file system used;
- passes the key to dm-crypt as a logon key in a private keyring that is revoked after the table is loaded, and
  wipes every copy, on failure or timeout too;
- logs each table without key material, and reports state and the manifest in `/sys/kernel/quest2_handoff/`.

`dm_early_create()` is made callable after boot for this (`kernel/patches/0057-*`). The result is a block
device with the file's plaintext, which can be read in place; its checksum can be compared with the manifest's.
(observed: the device's checksum matched the manifest's)
