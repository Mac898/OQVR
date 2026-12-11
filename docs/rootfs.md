# The stage-2 rootfs

An Alpine Linux (aarch64) userland that the initramfs ([initramfs.md](initramfs.md)) is too small to carry: Python,
debugging tools, Wi-Fi station tools, `dropbear` and, for the GPU, Mesa's Turnip and the Vulkan tools. It lives in
RAM; nothing is written to device storage, apart from the app's volume file ([below](#the-read-write-volume-tool)). The build, the package list and the tools removed from it are in
[rootfs/README.md](../rootfs/README.md).

It reaches the headset in one of two ways:

- **The release root image.** On a boot without a host, the bring-up mounts the root image (the stage-2 rootfs plus
  the kernel modules and the client bundles, one squashfs carried in the app) read-only at `/stage2`
  ([initramfs.md](initramfs.md#the-bring-up-without-a-host)).
- **The tarball over USB.** On a host-driven boot, the host serves the tarball and the headset unpacks it into a
  tmpfs, as below.

Two programs of our own are in it. `/usr/local/bin/vk-compute-smoke` is a headless Vulkan compute check; by default
it refuses any device that is not Qualcomm, so a CPU fallback can never pass as a GPU result.
`/usr/local/share/udhcpc/wlan-lease.script` sets a leased address on a `wlan*` interface and nothing else: no route
and no DNS, so `usb0` keeps its routes. It refuses a lease that overlaps `10.42.0.0/24`.

## The read-write volume tool

`/usr/local/sbin/oqvr-rwvol` is the one program that formats, checks, mounts or closes the app's read-write volume
(`/dev/mapper/qkx-vol`, [hardware/storage.md](hardware/storage.md#the-read-write-volume)). It names no other device.
`status` reads the handoff's volume line. `open DIR` makes ext4 on an all-zero volume, else runs `e2fsck -p`, and mounts
it, and refuses a volume that holds neither zeros nor a filesystem or whose check leaves errors. `repair` and
`format erase` need the volume unmounted. `close` unmounts it everywhere, flushes the device's cache and removes the
mapper devices; the init runs it before a warm return when the volume was made read-write. The image keeps only `mke2fs` and `e2fsck` of `e2fsprogs`,
in a directory that only `oqvr-rwvol` uses. Mount options, mkfs flags and the build are in
[rootfs/README.md](../rootfs/README.md#the-read-write-volume-oqvr-rwvol). Nothing ever discards.

## The tarball over USB

`tools/serve-usb.py` on the host serves the tarball over HTTP on the USB link (`10.42.0.1`). `tools/dev s2-up` fetches
it into a 1 GiB tmpfs at `/stage2`, checks its SHA-256, extracts it and recursively bind-mounts `/proc`, `/sys`, `/dev`
and `/tmp` into it. `tools/dev s2` runs a command in the chroot and `tools/dev s2-down` takes it apart. The Wi-Fi
recipe that uses stage 2 is in [userspace/ssh/README.md](../userspace/ssh/README.md).

- The compressed tarball is about 110 MB with Mesa. The headset has about 5.3 GiB of RAM.
- With the dead-man on ([initramfs.md](initramfs.md#dead-man)), its timeout can be shorter than a stage-2 set-up;
  every heartbeat restarts it. With it off, nothing resets the device for a missing host.
- `/sys` is bind-mounted, so a debugfs mounted at `/sys/kernel/debug` shows up inside the chroot. Reading pin-control
  and GPIO debugfs files on this SoC can reset the device, and so can walking `/sys` recursively into such files.
  `s2-up` refuses if debugfs is mounted. The init mounts it, read-only, only on its no-UDC path.
- `/tmp` is shared with the init and its state files. A chroot program that creates `/tmp/oqvr/boot-return` returns
  the headset to Android; a first line in it ("NAME: why") becomes the reason the app shows after the return. One that creates `/tmp/oqvr/boot-reset` or `/tmp/oqvr/boot-warm.lock` makes the init treat a
  reset as already armed.
- `host/host-setup.sh --nfs` can export an optional NFS work share to the USB link (off by default). The kernel has an
  NFS client, but BusyBox has no NFS mount helper and the share is untested from the headset. Files move over HTTP.
