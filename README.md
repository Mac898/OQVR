# OQVR

Mainline Linux on the Meta Quest 2 (Snapdragon XR2 / SM8250, board "hollywood").

OQVR is a Linux 6.18 kernel with a Quest 2 device tree and driver patches, and a root filesystem that runs from RAM.
A kexec loader ([loader/](loader/README.md), from [quest-kexec](https://github.com/YusufOzmen01/quest-kexec)) starts it
from the running Android system. Linux writes nothing to the headset's storage, except into one volume file that
the app owns ([storage](docs/hardware/storage.md#the-read-write-volume)).

## Hardware

| Device | Support |
|---|---|
| Meta Quest 2 | Supported and tested |
| Meta Quest Pro | Not supported. A port is medium to large work ([compared with the Quest 2](docs/hardware/quest-pro.md)). Contributions welcome |
| Meta Quest 1 | No support planned |
| Meta Quest 3 / 3S | No kexec loader exists for their Android kernels. Contributions welcome |

## Getting started

Read [docs/safety.md](docs/safety.md) first. Some mistakes on this hardware can't be undone.

- [User guide](docs/user-guide.md): install the app, start Linux, stream from a PC
- [Building](docs/building.md): build everything yourself
- [Developer guide](docs/developer-guide.md): how the system fits together, and how to work on it
- [Release notes](docs/release/beta0.7.md): what is new in beta0.7 and what was tested
- [All documentation](docs/README.md), with the [hardware reference](docs/hardware/README.md)

## Status

"Works" means seen working on a headset, in most cases one unit and an earlier build than the code here. "Not run" means
the code is here and has not run on a headset.

| Part | State |
|---|---|
| CPUs, frequency scaling, idle, fan | Works. The clock limits for a hot chip: not run |
| Display (120 Hz), GPU (Turnip) | Works. 90 and 72 Hz for applications: seen on a table only |
| Wi-Fi, SSH, USB network link | Works; SSH and streaming over IPv4 only. In about 1 of 60 starts the Wi-Fi chip does not come up |
| IMU, proximity sensor, lens slider, keys | Works |
| Tracking cameras | Works while the display is on |
| Speaker, headphones, microphones | Works |
| Video decoder | Works with limits: HEVC is clean at 120 fps, H.264 shows artefacts. In about 1 of 75 starts it does not come up |
| Battery gauge | Works. Its readings decide when Linux charges, and a low or hot battery returns the headset to Android. Linux never writes to it |
| Charging | Works with limits: at most 0.5 A, up to 4.10 V, so the battery can drain with the cable in. Faster charging is off; 0.70 A has run on a table, more has not |
| Internal storage | Read only. One 10 GiB file that the app owns is writable ([what was tested](docs/hardware/storage.md#what-was-tested)) |
| OpenXR (Monado) with 6DoF head tracking | Works with limits: the lobby runs at 120 Hz. The boundary: tried once, worn |
| Streaming from a PC (WiVRn, 120 fps) | Works with limits: a 25-minute worn session with head tracking peaked at 73.6 C. WiVRn v26.11 has streamed, not yet worn |
| Controllers: buttons, orientation, vibration | Works. No pairing in Linux |
| Controllers: position from their LEDs | Experimental: can lose tracking in very fast play and close to the headset |
| System menu on the Meta button, WayVR overlay | Experimental: used worn over the lobby, and in a Steam Link game before it had tabs. The Programs list works |
| SteamVR on the headset | Experimental: runs, with few new frames per second ([numbers](userspace/steamlink/README.md#frame-rates)) |
| Steam Link | Experimental: used worn with three games ([known issues](docs/release/beta0.7.md#known-issues)) |
| Bluetooth | Experimental: headphones and a gamepad pair from the menu; the headphones play sound. Keyboards, mice and gamepads in applications: not run |
| SteamVR imported from Valve's download | Works |
| [Packages](docs/packages.md): the VR programs and your own | The programs' packages work. Of others, one small test package has run. Updates from the package feed: not run |
| Sleep | Works on the power key. Falling asleep when taken off works, tried by covering the sensor by hand. Suspending the system: off, one suspend has run |
| Launch from the app, return to Android | Works, for developers |
| Hand tracking, games on the headset | Not run: build options, off by default |

The [roadmap](docs/release/roadmap.md) says what comes next. Help is welcome, in particular ports to other headsets. For a port, start with the
[Quest 2 hardware reference](docs/hardware/README.md), and [quest-pro.md](docs/hardware/quest-pro.md) for the Quest Pro.

## Layout

| Directory | Contents |
|---|---|
| [apk/](apk/README.md) | the Android app that launches Linux, and its build |
| [loader/](loader/README.md) | the kernel module that jumps from Android into Linux |
| [kexec/](kexec/README.md) | scripts that start your own kernel from a PC |
| [kernel/](kernel/README.md) | patches on Linux v6.18.55 |
| [initramfs/](initramfs/README.md) | the first boot stage and the headset's services |
| [rootfs/](rootfs/README.md) | sources of the root image: volume, Bluetooth, logs |
| [userspace/](userspace/README.md) | the VR programs: Turnip, Monado, WiVRn, tracking, tools |
| [meta-oqvr/](meta-oqvr/README.md) | the Yocto layer that builds all of it |
| [tools/](tools/README.md) | tools for the PC |
| [starter/](starter/README.md) | starts Linux without Android on headsets with an unlocked bootloader. Not usable yet: on a headset Linux got as far as its first stage |
| [installer/](installer/README.md) | the web page for headsets with an unlocked bootloader. It cannot install yet |
| [host/](host/host-setup.sh) | one-time setup of the build PC |
| [docs/](docs/README.md) | guides and hardware reference |

## Licence

The project's own components are GPL-3.0-or-later ([LICENSE](LICENSE)). Other parts carry other licences, given
in each file's SPDX header and in the `LICENSE` file of any folder that differs:

| Part | Licence |
|---|---|
| [kernel/](kernel/LICENSE) | GPL-2.0, the kernel's licence. Device tree and binding files carry their upstream-style identifiers (`GPL-2.0-only OR BSD-2-Clause` or `BSD-3-Clause`) |
| [loader/](loader/LICENSE) | GPL-2.0, from [quest-kexec](https://github.com/YusufOzmen01/quest-kexec) through the fork [Mac898/quest-kexec](https://github.com/Mac898/quest-kexec) |
| [kexec/](kexec/LICENSE) | GPL-2.0, from [quest-kexec](https://github.com/YusufOzmen01/quest-kexec) |
| [initramfs/](initramfs/README.md): `init.sh`, `build.py`, `oqvr-service`, `oqvr-init-service` and `lib/service.sh` | GPL-2.0-only; all but `build.py` derived from quest-kexec's init |
| [userspace/monado/patches/](userspace/monado/patches/LICENSE) | BSL-1.0, Monado's licence |
| [userspace/wivrn/](userspace/wivrn/README.md) patches | GPL-3.0-or-later |
| [meta-oqvr/recipes-devtools/rust/](meta-oqvr/recipes-devtools/rust/LICENSE) | MIT, OpenEmbedded-Core's licence; its patches to Rust's sources MIT OR Apache-2.0, Rust's |
| Third-party files | Their own licence, stated in the file's SPDX header |

The binaries the app carries (kernel, BusyBox, the root image's packages) keep their own licences.

This project is not affiliated with or endorsed by Meta.
