# rootfs/

The stage-2 rootfs: an Alpine aarch64 userland (Python, strace, tcpdump, Mesa Turnip, Vulkan tools and more), and
the release root image built from it. How the headset uses them is in [docs/rootfs.md](../docs/rootfs.md). The
initramfs they run on top of is in [initramfs/](../initramfs/README.md). Licence: GPL-3.0-or-later.

Requirements: `podman`, `qemu-user-static` or `qemu-user-binfmt` with an aarch64 binfmt handler, Python 3, and
network access to the Alpine mirror. `host/host-setup.sh` installs and checks the host side. Builds run rootless in an
emulated arm64 container.

## The stage-2 tarball

```
rootfs/build.sh [NAME]      # -> rootfs/out/NAME.tar.gz (+ .sha256, .manifest.txt), stage2-latest.tar.gz link
```

`NAME` defaults to `stage2-YYYYMMDD`, and `OUT` sets another output directory. `build.sh` runs
`build-in-container.sh` in an arm64 `alpine:3.23` container pinned by digest. `STAGE2_IMAGE` or `BUILD_IMAGE`,
`ALPINE_BRANCH` and `ALPINE_MIRROR` override the image, the repository branch (default the image's `vX.Y`) and the
mirror. The image is 3.23 because 3.24's Mesa fails the lavapipe self-test under qemu. The container script:

- Installs `packages.txt` into a clean root with `apk --root`: the base system, Python 3, `strace`, `evtest`,
  `i2c-tools`, `usbutils`, `pciutils`, `iproute2`, `tcpdump`, `dtc`, `dropbear`, `wpa_supplicant`, selected
  `util-linux` sub-packages, the GPU set (`mesa-vulkan-freedreno`, `vulkan-loader`, `vulkan-tools`, `drm_info`) and
  the Bluetooth set (`dbus`, `bluez`, `bluez-btmgmt`, `pipewire`, `wireplumber`, `pipewire-spa-bluez`,
  `pipewire-tools`). `util-linux` is installed per sub-package because the meta-package pulls in the partition tools.
- Deletes every tool that can write hardware or storage (`STRIP` in `build-in-container.sh`): the mkfs, partition,
  fsck and loop tools, flash tools, `hdparm`, `i2cset`/`i2ctransfer`, `setpci`, serial tools (the display backlight
  MCU is on a UART), `watchdog`/`wdctl`, `fbset`, `vkcube` (it can modeset through `VK_KHR_display`),
  `hwclock`/`rtcwake`, `switch_root`/`pivot_root`, and the Bluetooth tools that attach an HCI driver to any serial
  port (`btattach`, `hciattach`) or send other vendors' firmware commands (`bluemoon`, `hex2hcd`, `bccmd`).
- Removes PipeWire's ALSA, V4L2 and libcamera plugins and installs the Bluetooth start-up from `bt/` (see "Bluetooth"
  below).
- Keeps two programs of `e2fsprogs`, `mke2fs` and `e2fsck`, in `/usr/libexec/oqvr-rwvol/` (root only, not on
  `PATH`) and deletes the package's other programs. Only `oqvr-rwvol` runs them.
- Builds `/usr/local/sbin/oqvr-rwvol` (`rwvol/oqvr-rwvol.c`, static, root only) and runs its self-test. See "The
  read-write volume" below.
- Builds `/usr/local/bin/vk-compute-smoke` from `vkcompute/`, runs it once on lavapipe in the container with
  `--any-device`, and checks that its default mode refuses a CPU device. Lavapipe is never installed in the rootfs.
- Installs `udhcpc/wlan-lease.script` as `/usr/local/share/udhcpc/wlan-lease.script`.
- Writes the tarball, its SHA-256 and a manifest of the package versions.

The tarball is `.tar.gz` because the initramfs's BusyBox 1.36.1 `tar` has no zstd support. Serve it with
`tools/serve-usb.py` and fetch it with `tools/dev s2-up`.

`apk` installs the mirror's current packages, so two builds differ. `stage2-manifest.txt` is the manifest of the
stage-2 tarball the release image was built from: the Alpine release and every package with its version.

## The read-write volume (`oqvr-rwvol`)

The app's read-write volume (see [apk/](../apk/README.md)) reaches Linux as one device, `/dev/mapper/qkx-vol`. The
kernel's userdata handoff makes it only after every canary of the volume matched, and the UFS driver then accepts
writes to the volume's data blocks only. `oqvr-rwvol` is the one program that formats, checks or mounts it, and it
names no other device:

```
oqvr-rwvol status          the handoff's volume line, the device, its mounts, what it holds
oqvr-rwvol open DIR        new ext4 on an all-zero volume, else e2fsck -p; then mount on DIR
oqvr-rwvol repair          e2fsck -f -y on the unmounted volume
oqvr-rwvol format erase    new ext4 over the unmounted volume's contents
oqvr-rwvol close           unmount it everywhere, flush the device's cache, remove the volume's mapper devices
```

`open` refuses a volume that holds neither zeros nor a filesystem, and one whose check leaves errors, so the first
mount of a boot always follows a fresh `mke2fs` or a passing `e2fsck`. mkfs: `mke2fs -q -t ext4 -E nodiscard -L
oqvr-vol`. Mount options: `noatime,nodev,nosuid,nodiscard,barrier=1,data=ordered,errors=remount-ro`. Nothing ever
discards. `open`, `repair` and `format` run in the image's root (they need `/usr/libexec/oqvr-rwvol`), for example
`chroot /stage2 /usr/local/sbin/oqvr-rwvol open /mnt`. `close` is static, so the init runs it from outside the image
before every return to Android, for at most 10 s ([initramfs/](../initramfs/README.md)).

The e2fsprogs commands it runs, always with `/dev/mapper/qkx-vol` as the device and nothing else:

```
open, all-zero volume:     /usr/libexec/oqvr-rwvol/mke2fs -q -t ext4 -E nodiscard -L oqvr-vol /dev/mapper/qkx-vol
open, ext2/3/4 volume:     /usr/libexec/oqvr-rwvol/e2fsck -p /dev/mapper/qkx-vol      (exit 0-3 passes)
repair:                    /usr/libexec/oqvr-rwvol/e2fsck -f -y /dev/mapper/qkx-vol   (exit 0-3 passes)
format erase:              /usr/libexec/oqvr-rwvol/mke2fs -q -F -t ext4 -E nodiscard -L oqvr-vol /dev/mapper/qkx-vol
```

`rwvol/test.sh [WORKDIR]` tests the order of operations and every refusal on the host, without root or a block
device: `test-fake.c` (LD_PRELOAD) stands in for sysfs, the handoff's status, the mount table, the mapper nodes and
the device-mapper control, and the volume is a 64 MiB loop file that the host's `mke2fs` and `e2fsck` really format,
check and repair.

## Bluetooth (`oqvr-bt`)

The kernel's HCI UART driver sets the QCA6390's Bluetooth core up when the bring-up loads it in full mode: it powers
the core, downloads the reviewed patch and configuration files into the core's RAM and brings `hci0` up
([docs/initramfs.md](../docs/initramfs.md), stages `bluetooth` and `bt`). `/usr/local/sbin/oqvr-bt` (`bt/oqvr-bt`)
then starts the userspace on that controller; nothing else starts it:

```
oqvr-bt up [ADDR]    the unit address (btmgmt public-addr, only if given), the system D-Bus, bluetoothd,
                     PipeWire and WirePlumber
oqvr-bt down         stops them and powers the controller off
oqvr-bt status       one line: the controller, its address, which daemons run
```

It loads no module, names no firmware file and sends no vendor command: the address goes through the kernel's
management interface, whose driver sends the one address command the HCI filter passes, and it is volatile (the core
forgets it at every power-down). Without an address, a controller whose configuration file holds none stays
unconfigured and `up` fails. PipeWire handles Bluetooth audio only (A2DP to headphones and speakers): the image has no
ALSA, V4L2 or libcamera plugin for it, and `bt/50-oqvr-bluetooth.conf` turns WirePlumber's audio and video monitors
off, so the headset's sound card stays the streaming client's and the cameras are never opened. Pairings live in
`/run/bluetooth` (`/var/lib/bluetooth` points there) and PipeWire's state in `/run/oqvr-pw`: both are RAM, gone at the
next boot. `pw-play` plays a test sound to the paired device (with `XDG_RUNTIME_DIR=/run/oqvr-pw`).

## The release root image (`build-image.py`)

```
rootfs/build-image.py --stage2 out/NAME.tar.gz --modules modules.tar.gz \
    --bundle opt/oqvr=oqvr-wv.tar.xz --bundle opt/oqvr=oqvr-ssh.tar.xz --bundle opt/oqvr=oqvr-slam.tar.xz \
    --file opt/oqvr/bin/oqvr-cam=OQVR_CAM:0755 --file opt/oqvr/bin/oqvr-ctrllink=CTRLLINK:0755 \
    --file opt/oqvr/lobby=../userspace/wivrn/lobby:0755 --file opt/oqvr/bin/oqvr-tcal=../userspace/slam/oqvr-tcal:0755 \
    --out DIR
```

The read-only root the headset mounts at `/stage2` when it comes up without a host. It holds the stage-2 rootfs as
built above, the kernel's module tree at `/lib/modules/<release>`, the client bundles under `/opt/oqvr`, the lobby
program `/opt/oqvr/lobby` and the tools the bring-up runs from it (such as `/opt/oqvr/bin/oqvr-ctrllink`,
[../userspace/oqvr-ctrllink](../userspace/oqvr-ctrllink/README.md)). It is one squashfs: gzip (the headset kernel has
the zlib decompressor only), 128 KiB blocks, no xattrs and every time fixed, so the same inputs and squashfs-tools give
the same bytes. It goes into the app as `assets/qkx/rootfs.sqfs` ([apk/](../apk/README.md)).

- **No firmware and nothing per unit inside.** The module tree's `firmware/` directory is left empty and stays as the
  mount point. The GPU, video, DSP and Wi-Fi firmware and the headset's calibration are read off the headset itself
  at run time. The builder refuses any path that looks like firmware, calibration, a key or a network credential.
- **No password login.** Every account of the stage-2 root is locked (`*` in `etc/shadow` and `etc/passwd`), since
  the Alpine root comes with an empty root password. A root password reaches the headset only as a hash, at run time.
- `--dev` builds a development image for your own headset instead. The module tree's `firmware/` is kept as the
  modules tarball has it, and each `--dev-file DEST=SRC[:MODE]` is added even where its path looks private (for
  example `opt/oqvr/user-default/optics.json`, a default the bring-up copies to `/etc/oqvr/user` when the user has
  none). Every other private path is still refused, and the first line of `IMAGE-INFO.txt` says it is a development
  image. Such an image holds the device's firmware and per-unit files: keep it to yourself and never publish or ship
  it.
- The tar stream is built in Python and fed to `sqfstar` (squashfs-tools 4.6 or later; `--sqfstar` names another
  binary), so the owners, modes and links of the stage-2 rootfs are kept without root. Bundle and file entries are
  owned by root. `--epoch` (default `SOURCE_DATE_EPOCH`, else a fixed date) sets the fixed time, `--name` the output name (default
  `rootfs.sqfs`) and `--note` adds a line to `IMAGE-INFO.txt`.
- Output: `rootfs.sqfs`, `rootfs.sqfs.sha256`, `IMAGE-INFO.txt` (every input with its sha256, also inside the image as
  `/opt/oqvr/IMAGE-INFO.txt`) and `CONTENTS.txt` (every path with type, mode, owner and size).
