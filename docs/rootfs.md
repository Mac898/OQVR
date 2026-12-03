# The stage-2 rootfs

A full Alpine Linux (aarch64) userland that the initramfs ([initramfs.md](initramfs.md)) is too small to carry:
Python, debugging tools, Wi-Fi station tools and, for the GPU, Mesa's Turnip and the Vulkan tools. After boot it is
pulled over the USB link into a tmpfs and entered with `chroot`. It lives in RAM; nothing is written to device
storage.

The build runs rootless (podman and qemu user-mode emulation for arm64) in an Alpine container pinned by digest
and a pinned repository branch. It needs the one-time host setup (`host/host-setup.sh`). The recipe and its
variables are in `rootfs/README.md`.

## Contents

- The package set is `rootfs/packages.txt`: base system, Python 3, `strace`, `evtest`, `i2c-tools`, `usbutils`,
  `pciutils`, `iproute2`, `tcpdump`, `dtc`, `dropbear`, `wpa_supplicant`, selected `util-linux` sub-packages and the
  GPU set (`mesa-vulkan-freedreno`, `vulkan-loader`, `vulkan-tools`, `drm_info`). `util-linux` is installed per
  sub-package because the meta-package would pull in the partition tools.
- Packages go into a clean root with `apk --root`, then every tool that can write hardware or storage is deleted
  again: `mkfs*`, `fdisk`/`sfdisk`/`parted`, `wipefs`, `losetup`, flash tools, `fsck`, `hdparm`,
  `i2cset`/`i2ctransfer`, `setpci`, serial tools (the display backlight MCU is on a UART), `watchdog`/`wdctl`,
  `fbset`, `vkcube` (it can modeset through `VK_KHR_display`), `hwclock`/`rtcwake` and `switch_root`/`pivot_root`.
  The list is `STRIP` in `rootfs/build-in-container.sh`.
- `/usr/local/bin/vk-compute-smoke` (source in `rootfs/vkcompute`) is a headless Vulkan compute check, run once
  against software Vulkan in the build container. By default it refuses to run on a non-Qualcomm device.
- `/usr/local/share/udhcpc/wlan-lease.script` sets a leased address on a `wlan*` interface and nothing else: no
  route, no DNS, so `usb0` keeps its routes. It refuses a lease that overlaps `10.42.0.0/24`.
- The tarball is `.tar.gz`, not `.tar.zst`: the initramfs BusyBox's `tar` handles gzip only. A build writes the
  tarball, its SHA-256 and a manifest of the package versions to `rootfs/out/`.

## On the headset

`tools/serve-usb.py` on the host serves the tarball over HTTP on the USB link (`10.42.0.1`). `tools/dev s2-up`
fetches it into a 1 GiB tmpfs at `/stage2`, checks its SHA-256, extracts it and recursively bind-mounts `/proc`,
`/sys`, `/dev` and `/tmp` into it; `tools/dev s2` runs a command in the chroot and `tools/dev s2-down` takes it
apart. The steps are in `tools/dev`. The Wi-Fi recipe that uses stage 2 is in `userspace/ssh/README.md`.

- The compressed tarball is about 110 MB with Mesa. The headset has about 5.3 GiB of RAM.
- With the dead-man on ([initramfs.md](initramfs.md)), its timeout can be shorter than a stage-2 set-up; every
  heartbeat restarts it. With it off, nothing resets the device for a missing host.
- `/sys` is bind-mounted, so a debugfs mounted at `/sys/kernel/debug` shows up inside the chroot. Reading
  pin-control and GPIO debugfs files on this SoC can reset the device, and so can walking `/sys` recursively into
  such files. `s2-up` refuses if debugfs is mounted. The init mounts it read-only only on its no-UDC path.
- `/tmp` is shared with the init and its state files. A chroot program that creates `/tmp/oqvr/boot-return` returns the
  headset to Android, and one that creates `/tmp/oqvr/boot-reset` or `/tmp/oqvr/boot-warm.lock` makes the init treat a reset as
  already armed.
- `host/host-setup.sh --nfs` can export an optional NFS work share to the USB link (off by default). The kernel
  has an NFS client, but BusyBox has no NFS mount helper and the share is untested from the headset; files move
  over HTTP.
