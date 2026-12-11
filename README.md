# OQVR

Mainline Linux on the Meta Quest 2 (Snapdragon XR2 / SM8250, board "hollywood").

A Linux 6.18 kernel with a Quest 2 device tree and a patch series for the drivers it needs. The kexec loader
([loader/](loader/README.md), from [quest-kexec](https://github.com/Mac898/quest-kexec)) starts it from the running
Android system, and it runs from a root filesystem in RAM. Nothing is written to the headset's storage, except into
one optional volume file that the app owns ([storage](docs/hardware/storage.md#the-read-write-volume)).

## Hardware

| Device | Support |
|---|---|
| Meta Quest 2 | Supported and tested |
| Meta Quest Pro | Same SoC family as the Quest 2, so it should be an easy port. Contributions welcome |
| Meta Quest 1 | No support planned |
| Meta Quest 3 / 3S | No kexec loader exists for their Android kernels. Contributions welcome |

## Getting started

Read [docs/safety.md](docs/safety.md) first. Some mistakes on this hardware can't be undone.

| Guide | For |
|---|---|
| [User guide](docs/user-guide.md) | Using the beta: requirements, the app's settings, the lobby, streaming from a PC, recovery |
| [Developer guide](docs/developer-guide.md) | How the system fits together, the tools, logs, the core plan, contributing |
| [Building](docs/building.md) | Building everything in order: kernel, userspace, root image, initramfs, loader, APK, PC server |

Release notes: [docs/release/beta0.5.md](docs/release/beta0.5.md). To boot a kernel you built:
[docs/booting.md](docs/booting.md).

## Status

| Part | State |
|---|---|
| CPUs, cpufreq, thermal zones, fan | Works |
| CPU idle (per-CPU states) | Works: registered disabled; user space enables them on CPUs 0-6 |
| USB gadget Ethernet, with an optional root shell (an app option, off by default) | Works |
| Display (bonded DSI, 120 Hz, framebuffer console) | Works |
| GPU (Adreno 650, Turnip) | Works |
| Wi-Fi (QCA6390), SSH | Works |
| syncboss sensor hub: IMU stream, proximity sensor, controller link (no pairing) | Works |
| Tracking cameras (4x OV7251) | Works with the display up: the MCU triggers them on the display's TE |
| IPD slider (AS5510) | Works |
| Power and volume keys | Works |
| Audio: speaker, microphones, headphones (ADSP, CM7104, AK4331) | Works |
| Video decode (Venus) | Works with limits: HEVC is clean at 120 fps; H.264 shows picture artefacts |
| Battery gauge | Works, read-only |
| Charging | Works with limits: capped at 0.5 A, keepalive only |
| Internal storage (UFS) | Read-only, with the userdata handoff. An optional volume file that the app owns is writable through a block allowlist: untested on a headset |
| OpenXR (Monado) | Works with limits: 6DoF head tracking from the tracking cameras and IMU (add-on: [userspace/slam](userspace/slam/README.md)), recentre, floor height, boundary. Its own client and the WiVRn lobby run at 120 Hz. A client that needs more than about 3 ms of GPU time per frame makes the compositor miss frames |
| Monado service mode (several OpenXR applications, overlays) | Experimental: untested on a headset |
| Meta button and system menu | Experimental: the runtime owns the right Meta button, and a short press pauses the application through a focus change. No menu is drawn yet. Untested on a headset |
| SteamVR driver (an IPC client of the Monado service) | Not working yet: being tested on a PC |
| Streaming from a PC (WiVRn, HEVC hardware decode, 120 fps) | Works with limits: IPv4 only. A 25-minute worn session with head tracking peaked at 73.6 C |
| Controllers: buttons, sticks, triggers, orientation | Works: about 425,000 reports per controller in a worn session, none bad. Grip and trigger used in an app |
| Controllers: 6DoF position from their LEDs | Experimental: can still lose tracking in very fast play, and is weak with a controller close to the headset |
| Controllers: haptics | Works: the app's vibration option is on by default (kernel switch `quest2_syncboss.oqvr_ctrl_haptics`) |
| Soft sleep on the power key | Works |
| Android app that launches Linux (adb install, root through Magisk) | Works with limits: for developers ([release notes](docs/release/beta0.5.md)) |
| Linux-to-Linux kexec, warm return to Android | Works |
| Bluetooth | Not enabled: the device tree describes the core and the driver has a query-only mode that downloads nothing |
| IPv6 | Not enabled |

Per-part detail is in the [hardware reference](docs/hardware/README.md).

## Plans

A plan, not a promise. Each release is a developer beta until 1.0, and the order changes as work lands. Detail:
[roadmap](docs/release/roadmap.md).

| Release | Focus |
|---|---|
| beta0.6 | Yocto as the build system; ALVR and Steam Link beside WiVRn; floor height found automatically; controller tracking in fast play and with a controller held low |
| beta0.7 | Bluetooth; menus and warnings inside the headset (Wi-Fi, volume, pairing, battery, heat) |
| beta0.8 | Hardware offloads (display planes, DSPs); deeper sleep and lower power; charging above the 0.5 A keepalive; pairing new controllers |
| beta0.9 | Hand tracking; a boundary kept by the headset; passthrough from the tracking cameras |
| beta1.0 | An install and update path for people who are not developers; polish |

Help is welcome, in particular ports to other headsets (see [Hardware](#hardware)).

## Layout

| Directory | Contents |
|---|---|
| [kernel/](kernel/README.md) | Patch series against Linux v6.18.55 (device tree, drivers, config fragments), debug patches, `build.sh`, the release's module list |
| [loader/](loader/README.md) | The kexec loader the app boots Linux with (from quest-kexec), one build per Android kernel group |
| [initramfs/](initramfs/README.md) | Rootless (podman) build of the initramfs the kernel boots into |
| [meta-oqvr/](meta-oqvr/README.md) | Yocto layer: the first step builds the toolchain and a minimal root image |
| [rootfs/](rootfs/README.md) | Rootless (podman) build of the optional stage-2 Alpine rootfs, and the root image the app carries |
| [apk/](apk/README.md) | The Android app (options, launch through Magisk root, status, version check, reports) and its container build |
| [userspace/](userspace/README.md) | Turnip, Monado with its Quest 2 patches, the SLAM add-on, the WiVRn client, camera, controller link and GPU tools, SSH over Wi-Fi |
| [tools/](tools/README.md) | Host tools: `dev` (headset shell client with a command denylist), USB file server, LED-code decoder, syncboss IMU capture, DTB and config diff tools, stream latency measurement |
| [host/](host/host-setup.sh) | One-time host setup (qemu binfmt, podman, optional NFS share) |
| [docs/](docs/README.md) | Safety, the user, developer and build guides, release notes, booting, initramfs, rootfs, userspace, LED code, hardware reference |

## Licence

The project's own components are GPL-3.0-or-later ([LICENSE](LICENSE)). Other parts carry other licences, given
in each file's SPDX header and in the `LICENSE` file of any folder that differs:

| Part | Licence |
|---|---|
| [kernel/](kernel/LICENSE) | GPL-2.0, the kernel's licence. Device tree and binding files carry their upstream-style identifiers (`GPL-2.0-only OR BSD-2-Clause` or `BSD-3-Clause`) |
| [loader/](loader/LICENSE) | GPL-2.0, from [quest-kexec](https://github.com/YusufOzmen01/quest-kexec) through the fork [Mac898/quest-kexec](https://github.com/Mac898/quest-kexec) |
| [userspace/monado/patches/](userspace/monado/patches/LICENSE) | BSL-1.0, Monado's licence |
| [userspace/wivrn/](userspace/wivrn/README.md) patches | GPL-3.0-or-later |
| Third-party files | Their own licence, stated in the file's SPDX header |

The binaries the app carries (kernel, BusyBox, Alpine packages) keep their own licences.

This project is not affiliated with or endorsed by Meta.
