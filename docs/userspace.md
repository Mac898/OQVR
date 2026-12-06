# Userspace

The programs that run on the headset on top of the kernel, and the recipes that build them (`userspace/`). Each
directory builds into its own `out/` without root. The bundles carry their own glibc and the small tools are
static, so all of it runs from `/tmp` on the BusyBox initramfs ([initramfs.md](initramfs.md)) with no root
filesystem. `tools/serve-usb.py` serves a bundle over the USB link and the headset fetches it with `wget`; each
bundle ships a `SHA256SUMS`. `userspace/README.md` lists the directories; each has a README with the details.

| Program | State | Needs |
|---|---|---|
| Turnip (`turnip/`) | Works | the headset's own GPU firmware, which the app copies from Android at each launch ([hardware/gpu.md](hardware/gpu.md)) |
| Monado (`monado/`) | Works with limits: its own client and the WiVRn lobby, 6DoF head tracking with the SLAM add-on | Turnip, `msm.separate_gpu_kms=1`, an optics file |
| SLAM add-on (`slam/`) | Works: builds Basalt's tracking library and the SLAM-enabled Monado runtime | Monado, the tracking cameras |
| WiVRn client (`wivrn/`) | Works with limits: the lobby and streaming from a PC at 120 Hz, HEVC | Monado, Turnip, an optics file, the video decoder ([hardware/video-decode.md](hardware/video-decode.md)) |
| oqvr-cam (`oqvr-cam/`) | Works, with the display up | `/dev/syncboss0`, camss ([hardware/cameras.md](hardware/cameras.md)) |
| oqvr-ctrllink (`oqvr-ctrllink/`) | Works: controller reports, the calibration read the bring-up's `ctrlcal` stage uses | `/dev/syncboss0`, paired controllers |
| oqvr-gpu (`oqvr-gpu/`) | Works | the GPU |
| SSH over Wi-Fi (`ssh/`) | Works | the Wi-Fi modules and firmware ([hardware/wifi.md](hardware/wifi.md)), stage 2 |

## Turnip

Mesa's Vulkan driver for the Adreno 650, built unpatched from a pinned Mesa commit. The bundle holds the driver,
its Vulkan ICD manifest and the glibc it needs; the application brings the Vulkan loader. Monado takes its Turnip
from this bundle.

## Monado

An in-process OpenXR runtime: the `quest2` driver (head orientation from the syncboss IMU, IPD detent from the
AS5510, optionally the tracking cameras) and a compositor target that shows the output on the panel at 120 Hz
through msm-kms. The Quest 2 changes to upstream Monado are the series in `userspace/monado/patches/`; the
last patch adds the documentation of the driver and its environment switches. `oqvr-xrtest`, in `xrtest/`, is the
small OpenXR test client; other OpenXR applications are untested.

The driver does not start without an optics file. `make_optics.py` writes it on the host from `lens-profile.json`
(a lens model with default values) and your own headset's display calibration and IPD detent readings, which are
read from the headset and never written back. The file is your unit's calibration. The inputs and their formats
are in `userspace/monado/README.md`.

## SLAM add-on

6DoF head tracking. `userspace/slam/` builds [Basalt](https://gitlab.freedesktop.org/mateosss/basalt)'s
visual-inertial odometry as a library that Monado's SLAM tracker loads at run time, and the SLAM-enabled build of
the Monado runtime it pairs with. The quest2 driver feeds it two tracking cameras and the IMU. The recipe builds
from public sources and gives the release's add-on: the library differs only in its build-id and a build-host
string.

## WiVRn

The WiVRn streaming client as a native Linux OpenXR application: one process that loads the OpenXR loader, which
loads Monado's in-process runtime. Video is decoded by the SM8250 video core through V4L2, or by FFmpeg on the
CPU. The lobby runs on the panel at 120 Hz and finds the PC over mDNS. It offers HEVC by default; `h264` is an
opt-out. The headset keeps one key, so a PC pairs with it once ([user guide](user-guide.md#the-lobby-and-pairing)). The series on upstream WiVRn and the run options are in
`userspace/wivrn/README.md`.

## oqvr-cam

A static capture tool for the four tracking cameras. It routes each sensor through camss, powers them by
streaming, and sends the syncboss MCU the camera commands the capture needs, so the MCU triggers the sensors. It
can send one exposure and gain setting, inside the limits the MCU accepts: outside them the MCU firmware may
assert and reset. Frames are written as PGM files with one statistics line per frame. The MCU commands are in [hardware/syncboss.md](hardware/syncboss.md).

## oqvr-gpu

A bounded first-open and command-submission test for the Adreno 650: opening the render node makes the kernel
load the GPU; `--write` submits one memory-write packet and checks the result. No shader and no display.

## SSH over Wi-Fi

A key-only root SSH server (dropbear, ed25519 only, no password login) on `wlan0`, behind an nft ingress filter
that admits SSH and multicast DNS answers (server discovery) from one subnet and drops everything else, including
the telnet port. The bundle holds no keys;
they are made on the host. The README covers the Wi-Fi firmware (taken from your own headset), the module list
and order, the credentials file and the bring-up and teardown. The radio is brought up and down by hand over the
USB link with stage 2 ([rootfs.md](rootfs.md)). The module unload order matters ([hardware/wifi.md](hardware/wifi.md)).
The front LED turns white when the SSH server runs (and telnet, if the USB shell is on).
