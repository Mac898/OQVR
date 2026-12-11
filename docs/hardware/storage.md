# Internal storage (UFS)

Read-only, with one exception. The UFS controller and its PHY are enabled and the disk appears, but the host driver
sends no write to the device, except to the blocks of one volume file that the app owns
([below](#the-read-write-volume)). Without that volume the driver sends none at all. The SD controller (`sdhc_2`) is
disabled. The kernel has no ext4 or f2fs driver. The consumers of the disk are the userdata handoff and the volume.
The volume is untested on a headset.

## Hardware

- UFS host controller `ufshc@1d84000` with a QMP UFS PHY, in `sm8250.dtsi`. The project DTS supplies it as the
  downstream kernel does: VCC from pm8150_l17 (2.952 V, the top of the device's 2.504-2.952 V request), VCCQ
  from pm8150_l6 (1.2 V), VCCQ2 from pm8150_s4 (1.8 V), 800 mA each; the PHY from pm8150_l5 (0.88 V) and
  pm8150_l9 (1.2 V). The VCC and VCCQ rails are `regulator-always-on` so the device is never powered down
  without notice. (confirmed, DTS)
- The device reset line is gpio180 (the `ufs_reset` pin). The downstream kernel's shutdown leaves the device
  held in reset. The host pulses the line at probe, before link startup, as the downstream kernel does at every
  boot. (confirmed, DTS)
- The controller's `iommus` property is deleted. The secure world programs its streams, and the apps SMMU
  driver does not attach them ([smmu.md](smmu.md)).
- The device exposes one disk, `sda`, with nine partitions; the last is `userdata`. (observed)

## The read-only mode

`CONFIG_SCSI_UFSHCD_READ_ONLY` (`kernel/patches/0057-*`, set in `quest2.config`) changes the host driver so that
nothing it does can modify the device:

| Layer | Rule |
|---|---|
| SCSI commands | Only TEST UNIT READY, REQUEST SENSE, READ(6/10/16), INQUIRY, READ CAPACITY(10/16), MODE SENSE(10) and REPORT LUNS reach the device. Anything else (WRITE, UNMAP, FORMAT, SYNCHRONIZE CACHE, START STOP UNIT) completes with DATA PROTECT / WRITE PROTECTED sense. |
| Query requests | Reads, plus setting `fDeviceInit`, which initialisation requires. Raw UPIU and RPMB requests are refused. |
| Probe | No write of `bActiveICCLevel`, Write Booster, exception event control, background operation, timestamp or `bRefClkFreq` settings. |
| Power | Clock gating, clock scaling, auto-hibernate, auto background operations and runtime device power modes are off. Shutdown sends no START STOP UNIT. |
| Logical units | Only unit 0 and the UFS device well-known unit are added: no RPMB, boot or other units. Unit 0 carries the `no_write` flag, so `sd` reports the disk write protected and marks it read-only before it is added. Partitions inherit that. |

Every refusal logs one rate-limited `read-only: refused ...` line. A write open fails with `EROFS`. (confirmed)

With the shipped stack the disk and all nine partitions are read-only, the write-protect state is set, no
command is refused and no error handler runs. (observed)

`ufshcd-core`, with the read-only mode, is built in (`kernel/patches/0105-*`), so the mode is in force from the first
command. `ufshcd-pltfrm`, `ufs-qcom` and `phy-qcom-qmp-ufs` are modules, listed in `kernel/modules-allow.txt`.

### The write allowlist

`kernel/patches/0103-*` adds one exception to the table above, once per boot and with no sysfs, ioctl or module
parameter to reach it. A kernel user gives the driver one partition of unit 0 and a list of its block ranges. The
ranges must be non-empty, aligned to the logical block size, inside the partition and without overlap. The first call
seals the list for the boot, whatever its outcome. From then on:

- WRITE(10) and WRITE(16) that lie wholly inside one range, and SYNCHRONIZE CACHE(10/16), reach unit 0;
- everything else stays refused: the other write commands, a write that leaves a range or spans two, writes to any
  other unit, query writes, raw UPIU and RPMB requests;
- the partitions and the whole-disk node of unit 0 stay read-only for the disk driver, except the partition holding
  the ranges, which reads writable. The unit's write-protect state is read again so that cache flushes work.

The decision logic has KUnit tests (`kernel/patches/0104-*`). The handoff consumer is the only caller, and with no
volume it seals an empty list.

## Userdata handoff

The loader can leave two reserved RAM regions for the kernel: a 4 KiB key page and a 1 MiB metadata region (a
manifest and, for up to four files, the inode number, size and the partition block map). Both carry a shared
random nonce and a CRC-32C. The reserved-memory nodes are in the DTS (`qkx,key-handoff`, `qkx,handoff-meta`).
What the loader does to fill them is in [loader/](../../loader/README.md) (`module/handoff.c`,
`module/qkx_handoff.h`).

The built-in consumer (`kernel/patches/0058-*`, `0059-*`, `CONFIG_QUEST2_HANDOFF`):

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

`dm_early_create()` is made callable after boot for this (`kernel/patches/0058-*`). The result is a block
device with the file's plaintext, which can be read in place. Its checksum can be compared with the manifest's.
(observed: the device's checksum matched the manifest's)

## The read-write volume

The only storage Linux writes is one file in Android's data partition, made and pinned by the app
(`/data/misc/oqvr/rw-volume.img`, [apk/](../../apk/README.md#the-read-write-volume)). It is made of 2 MiB groups.
The first and last 4 KiB block of each group hold a canary: magic, version, group number, the group count, a nonce
and a CRC-32C. The loader passes the file as a last, read-write record of the handoff
([loader/](../../loader/README.md)), after which the consumer (`kernel/patches/0106-*`):

- checks that every extent is whole groups and that no block belongs to another mapped file or to itself;
- builds the usual read-only linear and crypt devices (`qkx-volt-ro`, `qkx-volc-ro`) and reads every canary through
  them. A wrong key, IV or extent decrypts a canary to random bytes, so one mismatch leaves the volume unused and
  read-only;
- only if all canaries match, gives the volume's data blocks, without the canary blocks, to the write allowlist, and
  builds `qkx-volt`, `qkx-volc` and `qkx-vol` read-write, each only if its table text equals the checked read-only
  one. `qkx-vol` joins the groups without their canary blocks, so a filesystem on it cannot overwrite one;
- passes no discard down;
- on every other path seals the allowlist empty.

The status file's `volume` line gives the outcome, and says so when a failure came after the allowlist took effect.

The device `/dev/mapper/qkx-vol` is formatted, checked and mounted only by `oqvr-rwvol`
([rootfs/](../../rootfs/README.md#the-read-write-volume-oqvr-rwvol)), which also closes it before a return to
Android: unmounted, the device's cache flushed, the mapper devices removed. Nothing mounts it by itself, and the
shipped kernel configuration has no ext4 driver, so `oqvr-rwvol open` has nothing to mount it with until the kernel
has one.

The init's storage check ([initramfs.md](../initramfs.md)) accepts one writable partition, the one under
`qkx-volt`, and only while the consumer reports the volume live. The whole disk and every other partition must read
read-only.
