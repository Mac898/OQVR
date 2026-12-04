# oqvr-ctrllink

A small, statically linked aarch64 tool for the Quest 2 Touch controllers on the mainline syncboss driver
([../../kernel](../../kernel/README.md), the syncboss SPI link patch). It wakes the controllers that are paired with
the headset, decodes their reports, reads each controller's calibration, and can program the controllers' LED
timing. The bring-up's `ctrlcal` stage ([../../docs/initramfs.md](../../docs/initramfs.md), `initramfs/oqvr-ctrlcal`)
runs its calibration read once per boot so the lobby's controllers can be tracked in 6DoF; the root image carries it
at `/opt/oqvr/bin/oqvr-ctrllink`. All of it is in `oqvr-ctrllink.c`; packet building and the report decoder are pure
functions in `ctrllink_proto.h`, covered by `--selftest`.

```
oqvr-ctrllink [--seconds 1..120] [--quiet] [--raw] [--no-enum]
              [--cal-read [--cal-out DIR]] [--led-schedule [--led-ontime 1..35] [--led-delay-adj US]]
oqvr-ctrllink --prox-cal HIGH,LOW,CANC [--seconds 1..120]
oqvr-ctrllink --selftest
```

## What it sends

Only packets the kernel driver's allowlist accepts (`sb_cmd_check()` in the syncboss patch); the builders in
`ctrllink_proto.h` refuse anything outside the same limits, and a packet the kernel still refuses (`EPERM`) ends that
feature with `refused by the kernel: no allowlist entry`. Every packet carries a sequence number 1..253.

| Packet | Bytes | Kernel kind |
|---|---|---|
| wireless mode read | `02 s 01 d2` | `SB_CMD_WL_GET_MODE` |
| beacon start / stop | `85 s 01 00` / `86 s 00` | `SB_CMD_WL_BEACON_START` / `_STOP` |
| connected devices | `02 s 01 7e` | `SB_CMD_WL_DEVICES` |
| controller register read | `02 s 15 8f <relay header, reg>`, reg 0x24, 0x25, 0x2f, 0x31, 0x32 (enumeration) and 0x28 (LED read-back); the builder takes only the kernel's `sb_wl_read_regs[]` | `SB_CMD_WL_REG_READ` |
| data ready | `03 s 16 8f <relay header, reg 09> 00` | `SB_CMD_WL_DATA_READY` |
| calibration read (`--cal-read`) | `02 s 1d 8f <relay header, reg 2b> <le32 offset, le32 32>`, 255 reads covering 0x1fe0 bytes | `SB_CMD_WL_CAL_READ` |
| camera slot schedule and commit (`--led-schedule`) | `03 s 45 ef <4 x 17-byte records>`, `03 s 01 64` | `SB_CMD_NICE_SLOTS`, `SB_CMD_NICE_COMMIT` |
| LED config (`--led-schedule`) | `03 s 21 8f <relay header, reg 28> <le32 period, le32 on-time, le32 delay>` | `SB_CMD_WL_LED_CONFIG` |
| proximity sensor (`--prox-cal`) | `03 s 02 d4 01`, `03 s 07 cd <le16 high, low, cancellation>`, `cb s 00`, `cc s 00` | `SB_CMD_PROX_*` |

The relay header is `{le64 controller id, 8 zero bytes, le16 timeout 0x960, 0, register}`. Nothing is written to a
controller except register 0x09 (data ready, 0) and, with `--led-schedule`, register 0x28; nothing goes to storage.

## Order

1. Opens `/dev/syncboss_control0` and `/dev/syncboss_stream0` (readers), then `/dev/syncboss0` (the MCU starts).
2. Wireless mode read, beacon start. The controllers have to be awake (press a button) to connect.
3. Unless `--no-enum`, once controllers report (at most 8 s): the device list, the information registers of each
   controller (raw bytes printed; a `0x7d` status answer prints as `status 0x...`), data ready.
4. `--cal-read`: each controller's calibration blob, 32 bytes per read. Only its shape is printed (JSON length,
   non-zero padding bytes, CRC-32 of the blob and of the cached form `le64 8160 + blob`). `--cal-out DIR` writes
   `DIR/<id as %016llx>.bin` (the cached form, mode 600) for the Monado driver's `OQVR_CTRL_CAL_DIR`; use a RAM
   directory. The blob holds the controller's serial number: keep it out of logs and repositories.
5. `--led-schedule`: four camera slots (tracking on 0 and 2 with their defaults, LED frames on 1 and 3 at 38 us and
   gain 0x30), committed, then register 0x28 = {33332, 19, 26498} us (period, on-time, delay) to each controller and
   a read-back. Re-sent when a controller first reports, reports again after more than 1 s, or acknowledges a
   different LED config (report field 11); at most once a second. `--led-ontime` and `--led-delay-adj` change the
   on-time and the delay within the kernel's limits. The slot schedule lives in MCU RAM and goes away at close.
6. Decodes reports for `--seconds` (button, touch and battery changes; stick and triggers at most 10 per second; a
   summary per controller each second: report count, IMU rate, |accel| in g, gyro, battery).
7. Beacon stop (also after SIGINT/SIGTERM or a failed start reply), mode read, close (the driver shuts the MCU down).

`--prox-cal HIGH,LOW,CANC` drives the headset's proximity sensor instead (config version 1, the unit's calibration,
enable; covered/uncovered reports for N seconds; disable). The values are the unit's own; there is no default.

## Build

```
userspace/oqvr-ctrllink/build.sh          # -> out/oqvr-ctrllink, out/SHA256SUMS, out/TOOLCHAIN.txt, out/build.log
userspace/oqvr-ctrllink/build.sh test     # host self-test under ASan/UBSan (host gcc)
```

The build runs in an x86_64 Ubuntu 26.04 container pinned by digest (rootless podman) with the aarch64 cross
compiler and glibc from the Ubuntu archive snapshot `UBUNTU_SNAPSHOT` (snapshot.ubuntu.com), so a rebuild gets the
same toolchain. The binary is static, stripped, without a build id and with source paths mapped, so it depends only
on the sources and that toolchain; `TOOLCHAIN.txt` lists the package versions. The self-test runs under
`qemu-aarch64` when the host has it. `OUT`, `IMAGE`, `UBUNTU_SNAPSHOT` and `APT_CACHE` (a shared `.deb` cache)
override the defaults. The CA certificates the container needs to reach the snapshot service come from the live
archive; they do not go into the binary.

The root image builder takes the binary as a file:
`rootfs/build-image.py ... --file opt/oqvr/bin/oqvr-ctrllink=out/oqvr-ctrllink:0755`.
