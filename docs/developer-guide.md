# Developer guide

Read [safety.md](safety.md) before you touch the hardware. Some mistakes on this headset cannot be undone, and there
is no serial console. Building: [building.md](building.md). Repository layout: [README](../README.md#layout). Using the
beta: [user guide](user-guide.md).

## How it fits together

1. **The Android app** ([apk/](../apk/README.md)) checks the headset, collects the user's settings and starts the
   loader as root.
2. **The loader** ([loader/](../loader/README.md), from [quest-kexec](https://github.com/Mac898/quest-kexec)) loads
   the kernel, device tree and initramfs and jumps into them. There is one build per Android kernel group. What it
   expects is in [booting.md](booting.md).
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
written to the headset's storage, except into the app's optional volume file ([storage](hardware/storage.md#the-read-write-volume)).

## Working on the hardware

[safety.md](safety.md) is the hazard list. In short: storage stays read-only (but for the app's volume file), MCU and radio firmware are never
programmed, charger and gauge settings are not touched, and secure memory is never read.

`tools/dev` is the client for the headset's shell ([tools/README.md](../tools/README.md)). `tools/dev sh` runs a
command there. Every command passes a denylist first: storage writers, flashing and MCU programming, secure and
physical memory, watchdog and I2C tools, writes into `/sys` and `/proc`, free-form reboot and kexec. The few writes
that are needed are fixed subcommands. `tools/dev check` tests a command against the list without sending it.
Free-form module loading needs `--allow-modules`. The release's own modules load with `mod-load`, which checks each
module's sha256 from `kernel/modules-allow.txt` on the headset. The list and the applets left out of the initramfs
catch slips. They are not a sandbox.

The USB shell is root with no password. With the app's option off it does not exist. `tools/serve-usb.py` serves
files to the headset over the USB link. `tools/led_code.py` decodes the LED blink code
([led-diag-code.md](led-diag-code.md)).

## Over SSH

With an SSH key and the root password set in the app, the headset runs an SSH server on `wlan0` that takes the key
or the password. An ingress filter admits the headset's own subnet and any extra subnets set in the app
([userspace/ssh/README.md](../userspace/ssh/README.md)). `tools/dev` uses it when `OQVR_DEV_TRANSPORT=ssh`, with
host-key pinning ([tools/README.md](../tools/README.md)). The USB shell is the other route, for development only.

## Logs on the headset

All in RAM. The init's logs go away at a reset ([initramfs.md](initramfs.md#logs)).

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

The compositor runs off the prime core, so CPU 7 stays free for applications. Each real-time role gets a CPU list
and a utilisation clamp. The compositor's clamp is 0-1024, with no frequency floor. `OQVR_CORE_PLAN=spread|prime|legacy`
picks the layout, and per-role variables such as `OQVR_COMP_CPUS` and `OQVR_COMP_UCLAMP` change it
([userspace/monado/PATCHES.md](../userspace/monado/PATCHES.md)). With 6DoF on, the client's workers run on CPUs 4-5
beside SLAM, leaving CPU 6 to the compositor ([initramfs.md](initramfs.md)). The kernel needs `CONFIG_UCLAMP_TASK`,
which the series enables. The power key's sleep lets CPUs 0-6 idle deeply, never CPU 7.

The WiVRn client's switches are listed in [userspace/wivrn/README.md](../userspace/wivrn/README.md) and `oqvr-wv-run`.

## Contributing

- Kernel changes are patches in `kernel/patches/`, one logical change each, with a kernel-style message and a
  `Signed-off-by`. `series` gives the order. A patch that only reads hardware and logs goes in `kernel/patches-debug/`.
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
- Bundles ship a `SHA256SUMS`, checked on the headset with `sha256sum -c` after the fetch.
- The initramfs and root image builds give the same bytes for the same inputs.
