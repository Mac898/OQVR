# initramfs/

The RAM-only root the mainline kernel boots into: `init.sh` as PID 1, a static BusyBox and a static kexec. It brings
up a USB-Ethernet gadget and a telnet shell and falls back to the watchdog when something hangs. Its monitor returns
to Android on its own when the battery is low or hot, when heat stays, when sensors go blind or after a kernel fault
(docs/initramfs.md). The host dead-man (`tools/dev heartbeat`) is off unless `oqvr_boot_deadman=SECONDS` is on the kernel
command line.

Shell programs beside it:

- `oqvr-client`: the streaming client's supervisor;
- `oqvr-status`, `oqvr-report` (a redacted log bundle);
- `oqvr-bringup`: the bring-up without a host, from the plan `bringup.plan` (the release's; `build.py
  --bringup-plan bringup.plan --boot-modules modules.tar.gz --root-sha HEX`);
- `oqvr-sleep`, `oqvr-sleepkey` and `oqvr-sleepd.c`: the power key's sleep;
- `oqvr-ctrlcal`: the Touch controllers' calibration read into RAM (read-only, bounded, once per boot unless no
  controller was awake), for the controllers' 6DoF tracker; run by `oqvr-bringup` and by a client start that asks for
  controller 6DoF.

Built rootlessly (podman with an emulated arm64 container via qemu binfmt); GPL-3.0-or-later; `init.sh` keeps the licence of the loader script it derives from.

Requirements: `podman`, `qemu-user-static`/`qemu-user-binfmt` with an aarch64 binfmt handler,
Python 3, network access to the Alpine mirror, kernel.org and busybox.net. `host/host-setup.sh`
installs and checks the host side. The boot vehicle that loads the kernel and initramfs is a
separate project: <https://github.com/Mac898/quest-kexec> (GPL-2.0, a fork of
<https://github.com/YusufOzmen01/quest-kexec>); `init.sh` is derived from its initramfs init script.

```
initramfs/build-static-tools.sh     # static BusyBox + kexec -> initramfs/out/static/
python3 -I initramfs/build.py       # -> initramfs/out/initramfs.cpio.gz (+ .sha256)
```

`build-static-tools.sh [OUTDIR]` downloads the upstream tarballs (sha256-checked) and builds, in an
arm64 Alpine container, **BusyBox 1.36.1** (`defconfig` + static, `busybox.config.fragment`; its
`--list` is exactly `busybox-applets.txt`, 401 applets) and **kexec-tools 2.0.32** (static). Output:
`busybox`, `kexec`, `busybox.applets`, `busybox.config`, `build-info.txt` (versions and sha256).
Env: `BUILD_IMAGE` (default `docker.io/library/alpine:3.24`, pinned by digest), `BUILD_JOBS`. The apk repositories
are pinned to that release's `vX.Y` branch (`ALPINE_BRANCH` overrides). It takes several minutes under qemu.

The build is reproducible: no timestamp in the BusyBox banner (`KCONFIG_NOTIMESTAMP`), a fixed `SOURCE_DATE_EPOCH`
and the pinned base image, so two builds with the same toolchain packages give the same bytes (any `BUILD_JOBS`). `build-info.txt` records the binaries' sha256 and the gcc/binutils/musl versions; the
stable branch can still update those packages, which would change the output.

`build.py` packs `init.sh`, BusyBox, kexec and the applet symlinks into a deterministic gzip newc
archive (same inputs, same bytes; at most 2 MiB, the payload staging limit). All inputs are explicit:

| Option | Default |
|---|---|
| `--busybox PATH` | `initramfs/out/static/busybox` |
| `--kexec PATH` | `initramfs/out/static/kexec` |
| `--firmware-dir DIR` | none (no firmware) |
| `--busybox-sha256 HEX`, `--kexec-sha256 HEX` | no pin; the sha256 of every input is printed |
| `--firmware-sha256 FILE=HEX` (repeatable; FILE = `a650_sqe.fw`, `a650_gmu.bin` or `a650_zap.elf`) | no pin; a pinned file must exist |
| `--init PATH` | `initramfs/init.sh` |
| `--output PATH` | `initramfs/out/initramfs.cpio.gz` |

Applets that could write hardware state (`reboot`, `dd`, `devmem`, `watchdog`, `i2cset`, `modprobe`,
mkfs/fdisk, ...) get no symlink; `insmod`/`rmmod` stay for `tools/dev mod-load`. This is a speed bump,
`tools/dev`'s denylist is the real guard.

**Adreno firmware is optional and never part of this repository.** The app copies the headset's own files from
Android at each launch (the `files` stage), so a release initramfs holds none. For development without the app,
with `--firmware-dir DIR` the
archive also carries `a650_sqe.fw` and `a650_gmu.bin` (from your own device, or from the
linux-firmware package) under `/lib/firmware/qcom/`, and `a650_zap.elf` as
`/lib/firmware/qcom/sm8250/oculus/hollywood/a650_zap.mbn`. The zap shader is signed for the device
and has to come from your own headset. Without the files the GPU modules cannot bring the GPU up.
An archive built with firmware contains device firmware and is not redistributable.
