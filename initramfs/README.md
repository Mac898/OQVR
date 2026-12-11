# initramfs/

The RAM-only root the mainline kernel boots into: `init.sh` as PID 1, a static BusyBox, a static kexec and the
init's helper programs. What it does on the headset is in [docs/initramfs.md](../docs/initramfs.md).

Licence: GPL-3.0-or-later, except `init.sh` and `build.py` (GPL-2.0-only). `init.sh` is derived from the initramfs
init of quest-kexec (<https://github.com/Mac898/quest-kexec>, GPL-2.0, a fork of
<https://github.com/YusufOzmen01/quest-kexec>) and keeps its licence.

## Files

| File | What |
|---|---|
| `init.sh` | the init, installed as `/init` |
| `oqvr-client` | the streaming client's supervisor |
| `oqvr-status`, `oqvr-report` | the state at a glance; a redacted log bundle |
| `oqvr-bringup` | the bring-up without a host |
| `bringup.plan` | the release's bring-up plan: modules in load order with sha256 pins, parameters and preconditions. Generated; do not edit |
| `plan_repin.py` | rewrites `bringup.plan` for your own kernel build: same modules, order and checks, new release and sha256s |
| `oqvr-sleep`, `oqvr-sleepkey`, `oqvr-sleepd.c` | the power key's soft sleep: hook, supervisor, daemon |
| `oqvr-menud.c` | the in-headset menus' backend: a root daemon on a Unix socket with a fixed verb list (its header) |
| `oqvr-ctrlcal` | reads the Touch controllers' calibration into RAM for their 6DoF tracker |
| `klog-patterns` | the kernel-log line classes the init counts and the host tools judge by |
| `busybox-applets.txt`, `busybox.config.fragment` | the expected applet list (401 applets); the BusyBox config on top of `defconfig` |
| `build-static-tools.sh`, `build-static-tools-in-container.sh` | static BusyBox and kexec |
| `build-oqvr-sleepd.sh` | static `oqvr-sleepd` |
| `build-oqvr-menud.sh` | static `oqvr-menud` |
| `build.py` | packs the archive |

## Requirements

`podman`, `qemu-user-static` or `qemu-user-binfmt` with an aarch64 binfmt handler, Python 3, and network access to
the Alpine mirror, kernel.org and busybox.net. `host/host-setup.sh` installs and checks the host side. Builds run
rootless in an emulated arm64 container.

## Building

```
initramfs/build-static-tools.sh     # static BusyBox + kexec -> initramfs/out/static/
initramfs/build-oqvr-sleepd.sh      # static oqvr-sleepd    -> initramfs/out/static/
initramfs/build-oqvr-menud.sh       # static oqvr-menud     -> initramfs/out/static/
python3 -I initramfs/build.py       # -> initramfs/out/initramfs.cpio.gz (+ .sha256)
```

`build-static-tools.sh [OUTDIR]` downloads the upstream tarballs (sha256-checked) and builds, in an arm64 Alpine
container, BusyBox 1.36.1 (`defconfig` plus `busybox.config.fragment`, static; its `--list` is exactly
`busybox-applets.txt`) and kexec-tools 2.0.32 (static). Output: `busybox`, `kexec`, `busybox.applets`,
`busybox.config` and `build-info.txt` (versions and sha256s). It takes several minutes under qemu.

`build-oqvr-sleepd.sh [OUTDIR]` builds `oqvr-sleepd` with musl in the same container: a few tens of KB, where a glibc
static build would not fit the 2 MiB limit. Output: `oqvr-sleepd` and `oqvr-sleepd.build-info.txt`.

Both take `BUILD_IMAGE` (default `docker.io/library/alpine:3.24`, pinned by digest) and `ALPINE_BRANCH` (default the
image's `vX.Y` branch). `build-static-tools.sh` also takes `BUILD_JOBS` (default 4).

The static builds are reproducible: no timestamp in the BusyBox banner (`KCONFIG_NOTIMESTAMP`), a fixed
`SOURCE_DATE_EPOCH` and the pinned base image, so two builds with the same toolchain packages give the same bytes at
any `BUILD_JOBS`. `build-info.txt` records the gcc, binutils and musl versions. The stable branch can still update
those packages, which would change the output.

### `build.py`

Packs the archive as a gzip newc cpio. Same inputs give the same bytes (fixed inode numbers, uid/gid 0, mtime 0). It
checks that BusyBox, kexec, `oqvr-sleepd` and `oqvr-menud` are static ARM64 ELF files and refuses an archive over 2 MiB, the loader's
staging limit. The sha256 of every input is printed.

| Option | Default |
|---|---|
| `--busybox PATH` | `initramfs/out/static/busybox` |
| `--kexec PATH` | `initramfs/out/static/kexec` |
| `--sleepd PATH` | none: no `/bin/oqvr-sleepd`, and `oqvr-sleepkey` says so |
| `--menud PATH` | none: no `/bin/oqvr-menud`, and the bring-up's `menud` stage is skipped |
| `--firmware-dir DIR` | none: no firmware |
| `--busybox-sha256 HEX`, `--kexec-sha256 HEX`, `--sleepd-sha256 HEX`, `--menud-sha256 HEX` | no pin |
| `--firmware-sha256 FILE=HEX` (repeatable; FILE is `a650_sqe.fw`, `a650_gmu.bin` or `a650_zap.elf`) | no pin; a pinned file must exist |
| `--bringup-plan PLAN` | none: no plan, so the init never starts the bring-up |
| `--boot-modules DIR\|TARBALL` | with a plan: the `.ko` files of its `display` and `ufs` groups, from a directory or the modules tarball; each must match its pin |
| `--root-sha HEX` | with a plan: adds `pin root HEX`, so the bring-up mounts only the root image with that sha256 (optional: the image is always checked against the launching app's manifest) |
| `--init PATH` | `initramfs/init.sh` |
| `--output PATH` | `initramfs/out/initramfs.cpio.gz` |

The release initramfs is built with `--bringup-plan bringup.plan --boot-modules modules.tar.gz`, without a root pin, so a
new root image does not need a new initramfs. For
your own kernel, `plan_repin.py bringup.plan modules.tar.gz OUT [--pin NAME=VALUE ...]` writes a plan with your
release string and module sha256s ([docs/building.md](../docs/building.md)).

The menus' backend is off by default. To run it, build with `--menud PATH` and give the plan the line `start menud`
(`plan_repin.py ... --start menud`): the bring-up then starts `oqvr-menud` in the background, always without
`--wifi` and `--bt`, and restarts it when it ends. Its socket is `/tmp/oqvr/menu/sock` (root only); programs in the root image
see the same path, since the image's `/tmp` is the initramfs's `/tmp`.

## What the archive holds

- `/init`, and `/bin/busybox` with one symlink per applet in `busybox-applets.txt`, except the applets that could
  change power state or write storage or hardware: `reboot`, `poweroff`, `halt`, `dd`, `devmem`, `shred`, the mkfs
  and partition tools, `blkdiscard`, `hdparm`, `fsfreeze`, the flash and UBI writers, `watchdog`, `hwclock`,
  `rtcwake`, `i2cset`, `i2ctransfer` and `modprobe` (`STRIPPED` in `build.py`). Without `modprobe` no module loads
  by itself. `insmod` and `rmmod` stay for `tools/dev mod-load`. The omission is a speed bump: `/bin/busybox
  <applet>` still works, so the denylist in `tools/dev` is the real guard.
- `/bin/oqvr-*`: the shell programs above and, with `--sleepd` and `--menud`, `/bin/oqvr-sleepd` and
  `/bin/oqvr-menud`.
- `/sbin/kexec`, for Linux-to-Linux reloads ([docs/booting.md](../docs/booting.md)).
- `/etc/klog-patterns`.
- With a plan: `/etc/oqvr/bringup.plan`, the display and UFS modules it loads first in `/lib/oqvr-boot/`, and the
  optics stage's `make_optics.py` and `lens-profile.json` (from `userspace/monado/`) in `/lib/oqvr-optics/`.
- `/etc/passwd`, `/etc/shadow` and `/etc/group` with root locked (`*`). The bring-up installs the password hash the
  user set.
- The device nodes `console`, `kmsg` and `null`.

## Adreno firmware

Optional, and never part of this repository. The app copies the headset's own files from Android at each launch, so
a release initramfs holds none. For development without the app, `--firmware-dir DIR` adds `a650_sqe.fw` and
`a650_gmu.bin` (from your own device or the linux-firmware package) under `/lib/firmware/qcom/`, and `a650_zap.elf` as
`/lib/firmware/qcom/sm8250/oculus/hollywood/a650_zap.mbn`. The zap shader is signed for the device and has to come
from your own headset. Without these files the GPU modules cannot bring the GPU up. An archive built with firmware
contains device firmware and is not redistributable.
