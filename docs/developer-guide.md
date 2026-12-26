# Developer guide

Read [safety.md](safety.md) before you touch the hardware. Some mistakes on this headset cannot be undone, and there is no
serial console.

## How it fits together

1. **The app** ([apk/](../apk/README.md)) checks the headset, packs the user's settings and starts the loader as root.
2. **The loader** ([loader/](../loader/README.md)) puts the kernel into memory and jumps into it
   ([booting](booting.md)).
3. **The kernel** ([kernel/](../kernel/README.md)) is Linux 6.18 with a Quest 2 device tree and patches. It keeps the state
   Android left in the hardware.
4. **Stage 1** ([initramfs/](../initramfs/README.md)) starts the watchdog and the monitor, checks the root image and
   switches to it.
5. **Stage 2** ([rootfs/](../rootfs/README.md)) is that read-only image: systemd runs every service as a unit.
6. **The VR programs** ([userspace/](../userspace/README.md)): Monado's service owns the sensors and the panel, and the
   WiVRn client is the lobby and the stream.

The return to Android is a warm reset that keeps RAM, so the last session's log can be read afterwards. Nothing is written
to the headset's storage except the app's [volume](hardware/storage.md#the-read-write-volume).

## Working on the headset

- **`tools/dev`** runs commands on the headset. It refuses many dangerous ones, but only as a tripwire: send nothing that is
  unsafe without it ([tools/](../tools/README.md#dev)). It uses the USB shell (the app's "USB debug shell" option) or SSH
  over Wi-Fi ([ssh/](../userspace/ssh/README.md#using-it)).
- `oqvr-status`, on the headset, shows the state at a glance.
- `oqvr-client stop` ends the lobby; `oqvr-client start COMMAND...` starts another client under the same supervision.

The rules for new code: storage stays read-only except the app's volume; the firmware of the microcontrollers and radios is
never programmed; the fuel gauge is never written; only the charger driver touches the charger, and its limits are not
raised without a source and a review; secure memory is never read.

### Logs on the headset

They are in RAM and gone after a reset, except the console, which the app's report carries as `linux-console`. With the
read-write volume, [copies stay on it](../rootfs/README.md#the-sessions-logs).

| Where | What |
|---|---|
| `/tmp/kernel.log` | the kernel |
| `/tmp/oqvr/log/stages`, `bringup.log` | the boot's stages and their output |
| `/tmp/oqvr/log/monitor` | the monitor's readings |
| `/tmp/oqvr/log/client.log`, `client-events` | the client's output, its starts and stops |
| `/tmp/oqvr/sleep/log` | sleep and wake |

`oqvr-report` packs them, redacted, into `/tmp/oqvr-report-*.tar.gz`.

### Which CPU does what

| CPUs | Work |
|---|---|
| 0-3 | the streaming client's workers, the IMU (3) |
| 4-5 | head tracking |
| 6 | the compositor |
| 7, the fastest | left to applications |

`OQVR_COMP_CPUS` and similar variables change it; `userspace/wivrn/oqvr-wv-run` describes them in its header. The kernel
needs `CONFIG_UCLAMP_TASK`.

## Contributing

- Kernel changes are patches in `kernel/patches/` against v6.18.55, one logical change each, with a kernel-style message
  and a `Signed-off-by`. A patch that only reads hardware and logs goes in `kernel/patches-debug/`. Userspace patches apply
  to the commit their recipe pins.
- A commit message in this repository is one terse line without a body.
- Comments explain why, not what. Kernel style in the kernel, PEP 8 in Python, POSIX `sh` with `set -eu` in scripts.
- Voltages, power sequences and clock rates come from the
  [downstream kernel](https://github.com/facebookincubator/oculus-linux-kernel) or a measurement. No guessing.
- Hardware facts go in [hardware/](hardware/README.md) with a [confidence label](README.md#conventions).
- No firmware, calibration, keys or passwords in the repository.

## Testing

- `meta-oqvr/scripts/oqvr-proto-qemu` boots both stages in qemu with stand-ins for the hardware.
- The app's build runs its own tests. Recipes fail when a bundle lacks a library it needs.
- `tools/dev check 'CMD'` tests a command against the denylist without a headset.
