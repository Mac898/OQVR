# Internal storage (UFS)

**Linux cannot write the internal storage, with one exception**: the blocks of one volume file that the app owns.
Without that volume the host driver sends the device no write at all. There is no f2fs driver, so Linux cannot mount
Android's data partition. The SD controller (`sdhc_2`) is off.

## Hardware

- Controller `ufshc@1d84000` with a QMP UFS PHY, as in `sm8250.dtsi`. (confirmed)
- Supplies as downstream: VCC pm8150_l17 (2.952 V), VCCQ pm8150_l6 (1.2 V), VCCQ2 pm8150_s4 (1.8 V), 800 mA each; PHY
  pm8150_l5 (0.88 V) and pm8150_l9 (1.2 V). VCC and VCCQ are always on, so the device never loses power without notice.
  (confirmed)
- One chip is the exception: an SKhynix HN8T05BZGKX015 does not answer after the jump until its power was off. When
  Android names this chip, the app changes the device tree of that launch: VCC and VCCQ are not always on, and the driver
  switches both off for 100 ms and on again once at probe (patches `0252` and `0253`). (observed)
- Reset is GPIO 180. Downstream leaves the device in reset at shutdown, so the host pulses the line at probe.
- The secure world programs the controller's SMMU streams, so its `iommus` property is deleted
  ([smmu.md](smmu.md)).
- One disk, `sda`, with nine partitions; the last is `userdata`. (observed)

## The read-only mode

`CONFIG_SCSI_UFSHCD_READ_ONLY` (patch `0057`) is built into the kernel, so it holds from the first command:

- Only reads and status commands reach the device. Every write, unmap, format, cache flush and power command fails as
  write protected.
- Query requests only read, apart from the one flag that initialisation needs. Raw UPIU and RPMB requests are refused.
- The probe changes no device setting, and power management of the device is off.
- Only unit 0 is added, marked read-only with all its partitions.
- Stage 1 can read the headset's firmware and calibration from Android's partitions instead of from the app's copy (the
  setting `own_files`, off by default). Its reader `oqvr-parts` opens them for reading only and mounts nothing: it follows
  the journal of `persist` in memory, checks `vendor` against its hash tree, and leaves `vendor` alone while an update
  is unfinished. The modem's partition is on unit 4, which a device tree property adds, read-only too. (observed)
  Reading the files this way has not run on a headset.

A refused command logs `read-only: refused ...`. (confirmed)

**The write allowlist** (patch `0103`) is the exception. Once per boot, a kernel user can hand the driver one partition and a
list of block ranges. After that call the list is sealed. Only writes that lie wholly inside one range, and cache
flushes, then reach the device. Nothing in user space can reach or change it. With no volume, an empty list is sealed.

## Files handed over from Android

The app's files (the APK, the user's files, the add-on image, the volume) stay where they are, encrypted in Android's
data partition. The [loader](../../loader/README.md) finds each file's blocks and key and leaves both in reserved RAM.
The kernel (`CONFIG_QUEST2_HANDOFF`, patches `0058` and `0059`):

- copies the keys and wipes them from RAM at every boot;
- checks both regions and that every block lies inside `userdata`, and refuses unless that partition is read-only;
- makes one read-only decrypted device per file (`/dev/mapper/qkx-apk0` and up);
- reports the state in `/sys/kernel/quest2_handoff/`, without key material.

## The read-write volume

The only storage Linux writes is one file, `/data/misc/oqvr/rw-volume.img`, which the app makes and pins
([what it is for](../user-guide.md#the-read-write-volume)). It guards against writing to a wrong place like this:

- The app writes a marked block (a canary) at both ends of each 2 MiB group of the file.
- Linux first maps the file read-only and reads every canary. A wrong key or block map turns one into random bytes, and a
  single mismatch leaves the volume unused and read-only.
- Only if all match do the data blocks, without the canaries, go to the write allowlist. The filesystem on
  `/dev/mapper/qkx-vol` cannot overwrite a canary. Discard is never passed down.
- Before the return to Android the volume is unmounted, flushed and closed. Android checks the canaries again.

The kernel side is patch `0106`. `rootfs/rwvol/` formats, checks, mounts and closes the volume
([rootfs/](../../rootfs/README.md#the-read-write-volume)).

No check finds damage to file contents: ext4 has checksums for its metadata, not for data.

The canaries prove only the first and last block of each group. Before the first format `oqvr-rwvol` therefore reads the
whole volume and formats it only if every byte is zero, as the app wrote it: another block of the storage would read as
random bytes through the volume's key. On a headset 10 GiB took 22 s.

### What was tested

- **On a headset** (confirmed): volumes of 64 MiB and 10 GiB were made, written, closed and reopened. The data was intact
  and every canary matched in Android afterwards.
- **Only in an emulated machine**: I/O errors, hanging storage, a close killed on its way, a kernel panic, and power loss
  between any two writes.
- **Not tested on a headset**: a volume larger than 10 GiB, and a power loss while the volume is mounted.
