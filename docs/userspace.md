# Userspace

The programs that run on the headset on top of the kernel. All of them run from RAM on the BusyBox initramfs
([initramfs.md](initramfs.md)) with no root filesystem: the bundles carry their own glibc and the small tools are
static. The release root image carries them under `/opt/oqvr` ([rootfs.md](rootfs.md)). Building them is in
[userspace/README.md](../userspace/README.md), and each program's own options are in its README.

| Program | State | Needs |
|---|---|---|
| [Turnip](../userspace/turnip/README.md) | Works | the headset's own GPU firmware, which the app copies from Android at each launch ([hardware/gpu.md](hardware/gpu.md)) |
| [Monado](../userspace/monado/README.md) | Works with limits: its own test client and the WiVRn client; other OpenXR applications are untested. Service mode and the system menu state: experimental | Turnip, `msm.separate_gpu_kms=1`, an optics file |
| SteamVR driver (`driver_monado_ipc`, in the Monado patches) | Not working yet: being tested on a PC, not run on the headset | a `monado-service` build |
| [SLAM add-on](../userspace/slam/README.md) | Works: 6DoF head tracking | Monado, the tracking cameras, the headset's tracking calibration |
| [WiVRn client](../userspace/wivrn/README.md) | Works with limits: the lobby and streaming from a PC at 120 Hz, HEVC | Monado, Turnip, an optics file, the video decoder ([hardware/video-decode.md](hardware/video-decode.md)) |
| [oqvr-cam](../userspace/oqvr-cam/README.md) | Works, with the display up | `/dev/syncboss0`, camss ([hardware/cameras.md](hardware/cameras.md)) |
| [oqvr-ctrllink](../userspace/oqvr-ctrllink/README.md) | Works: controller reports, the calibration read | `/dev/syncboss0`, paired controllers |
| [oqvr-gpu](../userspace/oqvr-gpu/README.md) | Works | the GPU |
| [SSH over Wi-Fi](../userspace/ssh/README.md) | Works | the Wi-Fi modules and firmware ([hardware/wifi.md](hardware/wifi.md)), stage 2 |

## The client stack

One process holds the whole VR stack. The bring-up's `client` stage starts `/opt/oqvr/lobby` through `oqvr-client`.
The lobby links the WiVRn bundle to `/tmp/oqvr/wv`, copies the user's optics file and proximity calibration into
`/tmp/oqvr/cal`, and runs `oqvr-wv-run lobby`. From there:

```
wivrn-client                      the WiVRn client (video: V4L2 on the video core, or FFmpeg on the CPU; sound: ALSA)
  -> libopenxr_loader.so.1        the Khronos OpenXR loader
    -> libopenxr_monado.so        Monado, in-process: the quest2 driver and the q2kms panel target
      -> libvulkan.so.1           the Khronos Vulkan loader
        -> libvulkan_freedreno.so Turnip, on the GPU's render node
```

The q2kms target shows the compositor's output on the panel at 120 Hz through the separate msm-kms card. It takes the
panel's plane from the console and gives it back when the process ends or the compositor stalls.

The quest2 driver reads its devices through the mainline drivers:

- the head's orientation from the syncboss IMU, and the IPD detent from the AS5510 (IIO);
- the Touch controllers (inputs, orientation, haptics) and the proximity sensor, through syncboss;
- the tracking cameras through V4L2. `oqvr-cam --setup-only` sets up the camss links first. The driver then streams
  the video nodes and runs `oqvr-cam-ctl`, which has `oqvr-cam --mcu start|stop` send the MCU's camera commands.

With 6DoF on, Monado loads the SLAM add-on's `libbasalt.so` through VIT and feeds it two tracking cameras and the IMU.
The controllers' position comes from their LEDs, seen by the same cameras.

Two bring-up stages prepare the per-unit data the client reads, both in RAM:

- `tcal`: `oqvr-tcal` checks the headset's tracking calibration and places it in `/tmp/oqvr/tcal` for SLAM.
- `ctrlcal`: `oqvr-ctrllink --cal-read` reads each controller's calibration into `/tmp/oqvr/ctrlcal` for the LED
  tracker.

Without them the client runs in 3DoF. The stages are in [initramfs.md](initramfs.md).

## Service mode

The client stack above runs Monado inside the application. A second Monado build (`XRT_FEATURE_SERVICE=ON`,
`XRT_MODULE_IPC=ON`) gives `monado-service`, which holds the driver and the panel target, and a runtime that is its IPC
client, so more than one OpenXR application can run (an overlay beside a game, or an OpenVR driver handing its frames
to Monado). The two builds are installed side by side. The applications need `XR_RUNTIME_JSON` and a shared
`XDG_RUNTIME_DIR`, where the service's socket is. `XR_OQVR_set_floor` reaches the service, and the render thread is
placed from each application's process, so the core plan applies. The steps are in `doc/quest2-native-linux.md`,
which patch 0046 extends ([patches](../userspace/monado/PATCHES.md)). Untested on the headset.

`driver_monado_ipc` (patch 0047) is a SteamVR driver that is an IPC client of the service: SteamVR renders into
swapchains the service allocates, and each present becomes one Monado frame. It has been run on a PC only, and does not
yet load in SteamVR's container: the container does not see the service's socket.

## The Meta button and the system menu

The runtime owns the right controller's Meta button (`OQVR_SYSTEM_BUTTON=runtime`, the default; `app` gives the click
to the application). The application never sees `/input/system/click`. A press released within 500 ms opens or closes
the system menu, and the hold recentres. While the menu is open every application session that is not an overlay goes
from focused to visible, so it pauses, and back to focused when the menu closes.

The menu's state is shared with `oqvr-menud`, the in-headset menus' backend ([initramfs.md](initramfs.md)): Monado
sends the state over the socket `OQVR_MENU_SOCK` (default `/tmp/oqvr/menu/sock`; `off` for none) and takes the
daemon's `menu open` and `menu closed` lines. Without the daemon the state still works. The daemon is off in the
release plan, and no menu is drawn yet. Untested on the headset.

## SSH

The bring-up's `net` and `ssh` stages run when `/etc/oqvr/user` holds a Wi-Fi credential. `oqvr-ssh filter` loads the
`wlan0` ingress filter before any Wi-Fi module loads. Then `wpa_supplicant` associates, DHCP sets the address, and
`oqvr-ssh up` starts dropbear on the `wlan0` address. The front LED turns white when the SSH server runs (and telnet,
if the USB shell is on). The manual steps over the USB link are in the [ssh README](../userspace/ssh/README.md).
