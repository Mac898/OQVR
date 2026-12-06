# Developer guide

For working on the kernel, the initramfs, the root image or the userspace. Read [safety.md](safety.md) before you touch
the hardware: some mistakes on this headset cannot be undone, and there is no serial console. To build everything, see
[building.md](building.md). To use the beta, see the [user guide](user-guide.md).

## How it fits together

1. **The Android app** ([apk/](../apk/README.md)) checks the headset, collects the user's settings and starts the
   loader as root.
2. **The loader** ([loader/](../loader/README.md), from [quest-kexec](https://github.com/Mac898/quest-kexec)) loads
   the kernel, device tree and initramfs and jumps into them; one build per Android kernel group, `loader/build.sh`. What it expects is in [booting.md](booting.md).
3. **The kernel** ([kernel/](../kernel/README.md)) is Linux 6.18 with the Quest 2 device tree and the patch series. It
   keeps the state Android left behind.
4. **The initramfs** ([initramfs.md](initramfs.md)) is PID 1: watchdog, monitor, LEDs, the power key, the optional USB
   shell, and the bring-up.
5. **The bring-up** (`oqvr-bringup`) loads the modules in order, unpacks the headset's own firmware and calibration,
   joins Wi-Fi, starts SSH and mounts the root image.
6. **The root image** ([rootfs.md](rootfs.md)) is a read-only squashfs at `/stage2`: Alpine, the kernel's modules and
   the bundles under `/opt/oqvr`.
7. **Monado and the WiVRn client** ([userspace.md](userspace.md)) run from the bundles: the OpenXR runtime, the lobby
   and the stream.

The return to Android is a warm reset that keeps RAM ([booting.md](booting.md#returning-to-android)). Nothing is
written to the headset's storage.

## Repository layout

| Directory | Contents |
|---|---|
| `kernel/` | Patch series, debug patches, `build.sh`, the module list `modules-allow.txt` |
| `initramfs/` | `init.sh`, the shell programs, `build.py`, the static tools build |
| `rootfs/` | The stage-2 build and `build-image.py`, which makes the root image |
| `userspace/` | Turnip, Monado, SLAM add-on, WiVRn, camera, controller, GPU and SSH recipes |
| `apk/` | The app, its root scripts and its build |
| `tools/` | Host tools |
| `host/` | `host-setup.sh` |
| `docs/` | These pages and the [hardware reference](hardware/README.md) |

## Host tools

[tools/README.md](../tools/README.md) lists them. The main one is `tools/dev`, a client for the headset's shell. Every
command passes a denylist first: storage writers, flashing and MCU programming, secure and physical memory, watchdog
and I2C tools, writes into `/sys` and `/proc`, free-form reboot and kexec. The few writes that are needed are fixed
subcommands. `tools/dev check` tests a command against the list without sending it. The list catches slips; it is not a
sandbox ([safety.md](safety.md)).

`tools/serve-usb.py` serves files to the headset over the USB link. `tools/led_code.py` decodes the LED blink code
([led-diag-code.md](led-diag-code.md)).

## Working on the hardware

- [safety.md](safety.md) is the hazard list. The short version: storage stays read-only, MCU and radio firmware are
  never programmed, charger and gauge settings are not touched, and secure memory is never read.
- The shell on the USB link is root with no password. With the app's option off it does not exist; SSH takes a key or
  the root password.
- `tools/dev sh` runs a command on the headset. Free-form module loading needs `--allow-modules`; the release's own
  modules load with `mod-load` and `kernel/modules-allow.txt`, which checks each module's sha256 on the headset.
- The initramfs omits applets that could write hardware. This is a speed bump, not a barrier.

## Over SSH

With the app's SSH key and root password set, the headset runs a key-only SSH server on `wlan0`, behind an ingress filter
for the headset's own subnet and any extra subnets set in the app ([userspace/ssh/README.md](../userspace/ssh/README.md)).
`tools/dev` uses it when `OQVR_DEV_TRANSPORT=ssh`, with host-key pinning ([tools/README.md](../tools/README.md)). The
USB shell is the other route, for development only.

## Logs on the headset

All in RAM; the init's logs go away at a reset ([initramfs.md](initramfs.md#logs)).

| Where | What |
|---|---|
| `/tmp/kernel.log` | The kernel log |
| `/tmp/oqvr/log/stages` | Boot stages from the bring-up |
| `/tmp/oqvr/log/bringup.log` | The bring-up script's output |
| `/tmp/oqvr/log/monitor` | The monitor's samples |
| `/tmp/oqvr/log/client.log`, `client-events` | The client's output, its starts and stops |
| `/tmp/oqvr/sleep/log` | The power key's sleep events |
| `/sys/fs/pstore/console-ramoops-0` (in Android) | The last session's console, kept by the warm return |

`oqvr-status` prints the state at a glance. `oqvr-report` packs the logs, redacted, into `/tmp/oqvr-report-*.tar.gz`.
The app's reports are described in [apk/README.md](../apk/README.md#the-report).

## The core plan and CPU switches

The compositor runs off the prime core: CPU 7 stays free for applications. Each real-time role gets a CPU list and a
utilisation clamp (the compositor's is 0-1024, no frequency floor). `OQVR_CORE_PLAN=spread|prime|legacy` picks the layout, and per-role variables such as
`OQVR_COMP_CPUS` and `OQVR_COMP_UCLAMP` change it ([userspace/monado/README.md](../userspace/monado/README.md)). With
6DoF on, the client's workers run on CPUs 4-5 beside SLAM, leaving CPU 6 to the compositor ([initramfs.md](initramfs.md)). The kernel needs
`CONFIG_UCLAMP_TASK`, which the series enables. The power key's sleep lets CPUs 0-6 idle deeply, never CPU 7.

The WiVRn client's switches are listed in [userspace/wivrn/README.md](../userspace/wivrn/README.md) and `oqvr-wv-run`.

## Contributing

- Kernel changes are patches in `kernel/patches/`, one logical change each, with a kernel-style message and a
  `Signed-off-by`. `series` gives the order. A patch that only reads hardware and logs goes to `kernel/patches-debug/`.
- Each patch applies to Linux v6.18.55. Userspace patches apply to the commit their README names.
- Every commit message in this repository is one terse line, with no body.
- Comments explain why, not what. Kernel style in the kernel, PEP 8 in Python, POSIX `sh` with `set -eu` in scripts.
- Regulator voltages, panel power sequences and clock rates come from the downstream kernel
  ([oculus-linux-kernel](https://github.com/facebookincubator/oculus-linux-kernel)) or from a measurement. No
  guessing.
- Hardware facts in [hardware/](hardware/README.md) carry a source and a confidence label.
- No firmware, calibration, keys or passwords in the repository.

## Testing

- `tools/dev check 'CMD'` tests the denylist offline.
- The container builds check themselves: the SLAM build loads its library through the VIT interface
  ([userspace/slam/README.md](../userspace/slam/README.md)), the stage-2 build runs a Vulkan compute check on software
  Vulkan, the controller tool has a host self-test, and the app build runs its own tests and `check_apk.py`.
- Bundles ship a `SHA256SUMS`. `sha256sum -c` checks them on the headset after the fetch.
- The initramfs and root image builds give the same bytes for the same inputs.
