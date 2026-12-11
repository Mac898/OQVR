# tools/

Host-side tools for a Quest 2 that runs the mainline initramfs ([initramfs/](../initramfs/README.md)). Everything here
is Python 3 standard library only, except `latency/`. Only `dev` talks to the headset. GPL-3.0-or-later. How the tools
fit into day-to-day work is in the [developer guide](../docs/developer-guide.md).

Requirements: Python 3.9+, `dtc` for `dtb_delta.py`, and for `latency/` numpy, podman and Pillow for MJPEG cameras.

## dev: headset command-line client

`tools/dev` talks to the root telnet shell the initramfs starts on the USB-Ethernet link (default `10.42.0.2:23`).
With `OQVR_DEV_TRANSPORT=ssh` it talks to the headset's SSH server instead, with a key and strict host-key pinning,
and the same shell, denylist and line limits. `tools/dev --help` lists every command.

```
tools/dev check 'CMD'            # offline: would CMD be refused?
tools/dev status                 # uptime, kernel, battery
tools/dev sh 'cat /proc/cpuinfo' # run a command (denylist-checked first)
tools/dev pull /tmp/x.log x.log  # copy a file off the headset
tools/dev heartbeat --loop 60    # refresh the init's dead-man timer
tools/dev return-android         # leave Linux (warm reset back to Android)
```

The dead-man only resets the headset when `oqvr_boot_deadman=` is on its command line.

| Subcommand | What it does |
|---|---|
| `battery [--csv]` | Battery capacity, temperature, status, voltage and current. |
| `log [N]` | The last N lines of the kernel log (`/tmp/kernel.log`). |
| `s2-up`, `s2`, `s2-down` | Fetch a stage-2 Alpine rootfs from `serve-usb.py` into a tmpfs, run commands chrooted in it, and unmount it. |
| `load-step` | Bounded CPU load under a host-side thermal guard. |
| `drain` | Spaced battery-gauge samples. |
| `fan-test`, `fan-duty` | Fan at full speed for 4 to 60 s, or the duty-to-rpm curve at idle temperatures. Both restore the fan's setting. |
| `cpufreq-cap` | Cap or uncap the maximum frequency of cpufreq policies 4 and 7, or show it. |
| `syncboss-txlen`, `fw-fallback` | Write the fixed value 248 to the syncboss transaction length. Turn the firmware loader's sysfs fallback on or off. |
| `mod-fetch`, `mod-load`, `mod-unload` | The module tarball into RAM, and one module from an allowlist ([below](#module-allowlist)). |
| `sysfs-set` | One sysfs write covered by an allowlist ([below](#module-allowlist)). |
| `kexec-self` | Same-device-tree kexec of a new kernel. |

### Safety model

Storage, PMIC and MCU interfaces on the headset can be damaged by a stray write, so every command passes a denylist
before it is sent. It refuses:

- persistent-storage writers, flashing and MCU programming;
- secure or physical memory access: `/dev/mem`, `/proc/kcore`, `/proc/<pid>/mem`, GPIO, pinctrl and IOMMU debugfs;
- fuse and NVMEM content, and `/sys/firmware` outside the devicetree (a plain `ls` may list them);
- watchdog and I2C tools;
- writes into `/sys`, `/proc` and configfs;
- recursive `rm`, unmounting system mounts, and `kill` without explicit PIDs;
- free-form reboot and kexec;
- free-form `insmod`, `rmmod` and `modprobe`, unless `--allow-modules` is given.

The few legitimate writes are fixed, hash-pinned subcommands that check themselves against the denylist first:
`fan-test`, `fan-duty`, `cpufreq-cap`, `syncboss-txlen`, `fw-fallback`, `mod-load`, `mod-unload`, `sysfs-set`,
`kexec-self`, `heartbeat` and `return-android`. `tools/dev check` runs the same test offline. The denylist guards
against slips and is not a sandbox: it cannot see through `eval` or string-assembled command names.

`tools/dev sh --allow-modules 'insmod ...'` (and `tools/dev check --allow-modules`) lets `insmod`, `rmmod` and
`modprobe` through for work on your own modules. Every other rule still applies. The `MOD_DENY` list (PMIC SDAM,
secure QFPROM, charger, fuel gauge, reboot-mode, ...) guards only `mod-load`, so with `--allow-modules` the choice of
module is yours. For the release's own modules use `mod-load` with `kernel/modules-allow.txt`, which also checks each
module's sha256 on the headset.

### Configuration

| Setting | Meaning |
|---|---|
| `OQVR_DEV_HOST` | Headset address, default `10.42.0.2`. |
| `OQVR_DEV_TRANSPORT` | `telnet` (default) or `ssh`. Nothing falls back to telnet. |
| `OQVR_DEV_SSH_KEY`, `OQVR_DEV_SSH_KNOWN_HOSTS` | With `ssh`: the client private key (no group or other access) and a known_hosts file whose every line pins the headset's host key under `OQVR_DEV_SSH_HOST_ALIAS` (default `quest2`). `OQVR_DEV_SSH_PORT` defaults to 22. |
| `OQVR_DEV_KEXEC_DIR`, `return-android --kexec-dir DIR` | A [quest-kexec](https://github.com/Mac898/quest-kexec) checkout. Needed only for `return-android` when the target runs the downstream quest-kexec boot, where it calls that project's `tools/return-android.sh`. Unset, `dev` says so and sends nothing. |
| `OQVR_DEV_LOG_DIR` | Where `load-step` and `drain` write logs without `--log` (default `logs/` in this checkout). `--log FILE` takes any path. |
| `OQVR_DEV_OUT_DIR` | Where `s2-up` finds stage-2 tarballs, and what `serve-usb.py` serves without `--dir` (default `rootfs/out/` in this checkout). |

### Module allowlist

There is no modprobe on the headset, so nothing autoloads. `mod-load LABEL --allow FILE` loads one module from an
allowlist file with the parameters written there and nothing else. `mod-unload LABEL --allow FILE` removes it. The
release's list is [kernel/modules-allow.txt](../kernel/modules-allow.txt), with the release in the header. `--sha` is
the sha256 of your own module tarball:

```
tools/dev mod-fetch REL --sha TARBALL_SHA256       # the module tarball into RAM on the headset
tools/dev mod-load msm --allow kernel/modules-allow.txt
```

Format, one entry per line (blank lines and `#` comments ignored):

```
release REL
LABEL kernel/<dir>/<name>.ko sha256:<64 hex> [param=value ...] [loaded:MODULE ...] [bound:DEVICE ...]
```

- `release`: exactly one. It equals `uname -r` and names the `lib/modules/REL` tree `mod-fetch` unpacked.
- `LABEL`: the name given to `mod-load` and `mod-unload` (lowercase, digits, `_ + . -`). Several labels may name the
  same `.ko` with different parameters.
- `sha256:` is required. The headset checks it again right before the insmod.
- `param=value`: module parameters, passed on the insmod line. Loadable modules don't see kernel command-line
  parameters. A value is at most 64 characters of `[A-Za-z0-9_.,:+-]`, except btqca's `fw_sha256`: 1 to 15
  comma-separated sha256 digests, the Bluetooth patch and configuration files the driver may download.
- `loaded:MODULE`: MODULE must be in `/proc/modules`. `bound:DEVICE`: `/sys/bus/platform/devices/DEVICE/driver` must
  exist. Dependencies are their own labels, loaded in order.

Modules matching `MOD_DENY` in `dev` (PMIC SDAM, secure QFPROM, charger, fuel gauge, reboot-mode, spidev, syncboss,
...) are refused whatever the file says. For your own build, copy the file, set `release`, and replace each hash with
`sha256sum lib/modules/REL/kernel/.../X.ko`.

`sysfs-set PATH VALUE --allow FILE` takes a sysfs allowlist: one `GLOB REGEX` rule per line. `GLOB` is a `/sys` path
where `*` matches inside one component. `REGEX` matches the whole value, one word of `[A-Za-z0-9_.,:+-]`, 1 to 64
characters. The fixed denylist in `dev` applies first and the file cannot widen it. Example:
`/sys/module/msm/parameters/oqvr_* -?[0-9]{1,9}|[YN]`.

## Other tools

| File | What it does |
|---|---|
| `serve-usb.py` | Read-only HTTP server for `rootfs/out/` (or `--dir`, or `$OQVR_DEV_OUT_DIR`) on `10.42.0.1:8000`, so the headset can `wget` the stage-2 tarball, module tarballs, or a kexec Image and initramfs. Refuses to bind off the USB link. |
| `streamperf.py` | A UDP test shaped like a video stream: `recv` on the headset, `send HOST` on the PC, `selftest` on the loopback. Reports throughput, loss, complete frames and per-frame delay variation. The receiver changes no system setting. |
| `syncboss_capture.py` | On the headset, inside the stage-2 chroot: powers the sensor MCU through the `quest2-syncboss` driver, sends only the two approved 4-byte IMU enable and disable packets, and records the streams to a `.sbcap` file (`capture`). `parse` and `cues` run on the host. |
| `led_code.py` | Reference encoder and decoder for the front-LED diagnostic code the init blinks when USB does not come up (`encode`, `collect`, `decode`, `video`, `worst`). See [docs/led-diag-code.md](../docs/led-diag-code.md). |
| `dtb_delta.py` | `dtc`-normalised diff of two DTBs. Flags regulator, clock, IOMMU, storage, MCU, reserved-memory, secure, power, watchdog and similar changes. |
| `kconfig_delta.py` | Diff of two kernel `.config` files. Flags storage, secure, reset/panic, kexec/modules, IOMMU, display/GPU and similar symbols. |
| `latency/` | Stream latency through the lens ([latency/README.md](latency/README.md)). |
