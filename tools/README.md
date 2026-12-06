# tools/

Host-side tools for working with a Quest 2 that runs the mainline initramfs
([initramfs/](../initramfs/README.md)). Everything here is Python 3 standard library only (except `latency/`);
nothing needs the headset except `dev` (and only for the commands that talk to it). GPL-3.0-or-later.

Requirements: Python 3.9+; `dtc` for `dtb_delta.py`; numpy (and Pillow for MJPEG cameras) and podman for
`latency/`.

## dev: headset command-line client

`tools/dev` talks to the root telnet shell the initramfs starts on the USB-Ethernet link
(default `10.42.0.2:23`, override with `OQVR_DEV_HOST`), or, with `OQVR_DEV_TRANSPORT=ssh`, to a key-only SSH server on the
headset (strict host-key pinning, the same shell, denylist and line limits). Run `tools/dev --help` for the full
command list.

```
tools/dev check 'CMD'            # offline: would CMD be refused?
tools/dev status                 # uptime, kernel, battery
tools/dev sh 'cat /proc/cpuinfo' # run a command (denylist-checked first)
tools/dev pull /tmp/x.log x.log  # copy a file off the headset
tools/dev heartbeat --loop 60    # refresh the init's dead-man timer (only with oqvr_boot_deadman= set)
tools/dev return-android         # leave Linux (warm reset back to Android)
```

**Safety model.** Storage, PMIC and MCU interfaces on the headset can be damaged by a stray write, so every
command passes a denylist before it is sent. It refuses persistent-storage writers, flashing and MCU
programming, secure/physical memory access (`/dev/mem`, `/proc/kcore`, `/proc/<pid>/mem`, GPIO/pinctrl and IOMMU
debugfs), fuse/NVMEM content and `/sys/firmware` outside the devicetree (a plain `ls` may list them), watchdog and I2C
tools, writes into `/sys`, `/proc` and configfs, recursive `rm`, unmounting system mounts, `kill` without
explicit PIDs, free-form reboot/kexec, and free-form insmod/rmmod/modprobe unless `--allow-modules` is given
(below). The few legitimate writes are fixed, hash-pinned
subcommands that self-check against the denylist first (`fan-test`, `cpufreq-cap`, `syncboss-txlen`,
`fw-fallback`, `mod-load`/`mod-unload`, `sysfs-set`, `kexec-self`, `heartbeat`, `return-android`). `tools/dev check`
runs the same test offline. It guards against slips and is not a sandbox: it cannot see through `eval` or
string-assembled command names.

**Free-form module commands.** `tools/dev sh --allow-modules 'insmod ...'` (and `tools/dev check --allow-modules`)
lets `insmod`, `rmmod` and `modprobe` through for development work on your own modules; every other rule still
applies. The `MOD_DENY` list (PMIC SDAM, secure QFPROM, charger, fuel gauge, reboot-mode, ...) guards only
`mod-load`, so with `--allow-modules` the choice of module is yours. For the release's own modules use `mod-load`
with `kernel/modules-allow.txt`, which also checks each module's sha256 on the headset.

Other subcommands: `s2-up`/`s2`/`s2-down` (fetch a stage-2 Alpine rootfs from `serve-usb.py`
into a tmpfs and chroot into it), `load-step` (bounded CPU load under a host-side thermal
guard), `drain` (spaced battery-gauge samples), `mod-fetch` (modules tarball into RAM),
`kexec-self` (same-device-tree kexec of a new kernel).

Configuration:

| Setting | Meaning |
|---|---|
| `OQVR_DEV_HOST` | headset address, default `10.42.0.2` |
| `OQVR_DEV_TRANSPORT` | `telnet` (default) or `ssh` |
| `OQVR_DEV_SSH_KEY`, `OQVR_DEV_SSH_KNOWN_HOSTS` | with `ssh`: the client private key (no group/other access) and a known_hosts file whose every line pins the headset's host key under `OQVR_DEV_SSH_HOST_ALIAS` (default `quest2`); `OQVR_DEV_SSH_PORT` defaults to 22. Nothing falls back to telnet |
| `OQVR_DEV_KEXEC_DIR` / `return-android --kexec-dir DIR` | a [quest-kexec](https://github.com/Mac898/quest-kexec) checkout; only needed for `return-android` when the target runs the downstream quest-kexec boot (it calls that project's `tools/return-android.sh`). `dev` says so and sends nothing if it is unset |
| `OQVR_DEV_LOG_DIR` | where `load-step` and `drain` write logs when `--log` is not given (default `logs/` in this checkout); `--log FILE` takes any path |
| `OQVR_DEV_OUT_DIR` | where `s2-up` finds stage-2 tarballs and what `serve-usb.py` serves without `--dir` (default `rootfs/out/` in this checkout) |

### Module allowlist

There is no modprobe on the headset, so nothing autoloads. `mod-load LABEL --allow FILE` loads one
module from an allowlist file with the parameters written there and nothing else; `mod-unload LABEL
--allow FILE` removes it. Each release ships its fixed list as
[kernel/modules-allow.txt](../kernel/modules-allow.txt), with the release in the header. `--sha` is the
sha256 of your own module tarball:

```
tools/dev mod-fetch REL --sha TARBALL_SHA256       # the module tarball into RAM on the headset
tools/dev mod-load msm --allow kernel/modules-allow.txt
```

Format, one entry per line (blank lines and `#` comments ignored):

```
release REL
LABEL kernel/<dir>/<name>.ko sha256:<64 hex> [param=value ...] [loaded:MODULE ...] [bound:DEVICE ...]
```

- `release`: exactly one; equals `uname -r` and names the `lib/modules/REL` tree `mod-fetch` unpacked.
- `LABEL`: the name given to `mod-load`/`mod-unload` (lowercase, digits, `_ + . -`). Several labels may
  name the same `.ko` with different parameters.
- `sha256:` is required; the headset re-checks it right before the insmod.
- `param=value`: module parameters, passed on the insmod line (loadable modules don't see kernel
  command-line parameters).
- `loaded:MODULE`: MODULE must be in `/proc/modules`. `bound:DEVICE`:
  `/sys/bus/platform/devices/DEVICE/driver` must exist. Dependencies are their own labels, loaded in order.

Modules matching `MOD_DENY` in `dev` (PMIC SDAM, secure QFPROM, charger, fuel gauge, reboot-mode,
spidev, syncboss, ...) are refused whatever the file says. A list for your own build: copy the file,
set `release`, and replace each hash with `sha256sum lib/modules/REL/kernel/.../X.ko`.

`sysfs-set PATH VALUE --allow FILE` takes a sysfs allowlist: one `GLOB REGEX` rule per line, `GLOB` a
`/sys` path where `*` matches inside one component, `REGEX` matching the whole value (one word of
`[A-Za-z0-9_.,:+-]`, 1 to 64 characters). The fixed denylist in `dev` applies first and can't be widened
by the file. Example: `/sys/module/msm/parameters/oqvr_* -?[0-9]{1,9}|[YN]`.

## Other tools

| File | What it does |
|---|---|
| `serve-usb.py` | read-only HTTP server for `rootfs/out/` (or `--dir`, or `$OQVR_DEV_OUT_DIR`) bound to `10.42.0.1` only, so the headset can `wget` the stage-2 tarball, module tarballs, or a kexec Image + initramfs. Refuses to bind off the USB link |
| `syncboss_capture.py` | on the headset, inside the stage-2 chroot: powers the sensor MCU through the `quest2-syncboss` driver, sends only the two approved 4-byte IMU enable/disable packets, records the streams to a `.sbcap` file (`capture`); `parse` and `cues` run on the host |
| `led_code.py` | reference encoder/decoder for the front-LED diagnostic code the init blinks when USB does not come up (`encode`, `collect`, `decode`, `video`, `worst`) |
| `dtb_delta.py` | `dtc`-normalised diff of two DTBs; flags regulator, clock, IOMMU, storage, MCU, reserved-memory, secure, power, watchdog and similar changes |
| `kconfig_delta.py` | diff of two kernel `.config` files; flags storage, secure, reset/panic, kexec/modules, IOMMU, display/GPU and similar symbols |
| `latency/` | stream latency through the lens: a camera at the lens reads a frame-counter strip that `oqvr-xrtest --timecode` draws on the PC, against the frame's submit time; compares two headset clients of the same WiVRn server ([latency/README.md](latency/README.md)) |
