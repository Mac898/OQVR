# Booting the kernel and returning to Android

The Quest 2's bootloader is locked. This project boots mainline Linux from a running, rooted Android with
**quest-kexec**, a kernel module that loads a new kernel and jumps into it without a reboot. The loader the app uses
is in [loader/](../loader/README.md) (GPL-2.0), from upstream <https://github.com/YusufOzmen01/quest-kexec> through
the fork <https://github.com/Mac898/quest-kexec>. How the headset is rooted is out of scope for this repository.

## What you need

1. A Quest 2 in rooted Android with adb working (`adb shell id` reports `uid=0`).
2. The three boot inputs, built by this repository ([building.md](building.md)):
   - `Image`: the mainline 6.18 arm64 kernel image, with text offset 0 (a normal upstream arm64 image). The loader's
     staging window limits kernel plus BSS to 48 MiB.
   - The device tree blob for `sm8250-oculus-hollywood`, at most 2 MiB.
   - The initramfs, a gzip newc cpio of at most 2 MiB ([initramfs.md](initramfs.md)).
3. A way to stage and jump. The app does it at each launch ([apk/README.md](../apk/README.md)). By hand, use the
   fork's capture, prepare and run steps over a USB cable from a Linux host.

## What the kernel expects from the loader

- **Entry state.** The kernel is entered at EL1 (not EL2: no KVM), MMU off, on CPU 0 only, with the DTB address in
  `x0`, as in the arm64 boot protocol. Secondary CPUs come up through PSCI (`enable-method = "psci"`, method `smc`).
- **Warm handoff.** The firmware side (secure monitor, RPMh, the SMMU, remote processors) was not reset, and the
  kernel inherits it. This is why the device tree leaves many blocks disabled, why the command line keeps the clocks,
  power domains and regulators that Android left on (the `*_ignore_unused` parameters), and why the apps SMMU runs in
  an inherit mode ([hardware/smmu.md](hardware/smmu.md)).
- **Power-domain votes.** The RPMh power domains still carry Android's votes, which the remote processors and DDR
  depend on. The kernel leaves the domains it never voted for as they are
  ([hardware/power-thermal.md](hardware/power-thermal.md) section 2).
- **Secure monitor.** When it probes, the mainline SCM driver writes a download-mode setting. Without a
  `qcom,dload-mode` property its fallback value selects a full memory dump on the next reset. Our patch
  (`kernel/patches/0006-*`) skips that write unless the DT carries `qcom,dload-mode`. This DTS does not, so the setting
  stays as Android left it. The patch also asks whether the wait-queue service exists before using it, builds the
  QTEE probe only with `QCOMTEE`, and logs the remaining boot calls in one line. The SCM driver is built in.
  `driver_async_probe=qcom_scm` moves its probe to a worker thread, so a hang there is caught and logged.
- **Reserved memory.** The loader adds no-map reservations to the DTB for memory the secure side still owns. The
  kernel must honour them, so they have to stay in the DTB it is given.
- **Watchdog.** The kernel keeps the SoC watchdog node enabled and the driver built in, and the init takes the
  watchdog over as its first act. With `watchdog.open_timeout=90` on the command line, a kernel that never reaches
  init is reset about 90 s after entry, so a stalled boot returns to Android instead of hanging.
- **Log retention.** The kernel writes its console to a ramoops region in RAM. A warm reset keeps it, so Android can
  read it afterwards (see [Returning to Android](#returning-to-android)).

### Command line

The loader passes the command line for the first jump. `tools/dev kexec-self --cmdline` builds it for
Linux-to-Linux reloads. It covers the init (`rdinit=`), the `*_ignore_unused` options, console and log-buffer
settings, `panic=10` (a warm restart together with the warm-reset driver's `oqvr_boot_on_panic`), the watchdog
open-timeout, and `driver_async_probe=` for the two probes that talk to firmware, so a hang there is caught by the
stall detector and leaves a log. The full line and the module parameters are in
[kernel/README.md](../kernel/README.md).

The init reads three parameters of its own ([initramfs.md](initramfs.md)):

| Parameter | Effect |
|---|---|
| `oqvr_boot_deadman=SECONDS` | A host drives the boot and the host dead-man is on. Without it the headset runs on its own. |
| `oqvr_boot_console=login` | The telnet shell asks for root's password instead of opening a shell. Any value means a login. |
| `oqvr_sleep_mode=on[,...]` | The power key's soft sleep, when the headset runs on its own. |

## After the jump

- The init creates a USB gadget: USB Ethernet (ECM), `1d6b:0105`, with fixed MAC addresses (host
  `02:51:4b:58:00:01`, device `02:51:4b:58:00:02`). Your system names the host interface (often
  `enx02514b580001`), and the name stays the same across boots.
- The headset is `10.42.0.2` and the host is `10.42.0.1` (the headset runs a DHCP server with a single lease).
- The shell is telnet: `telnet 10.42.0.2 23` gives a root shell with no password and no authentication. A launch
  from the Android app starts it only if the app's "USB debug shell on Linux" option is on. Other boots always start
  it. It listens on the USB link address only. Anyone who can reach that link can run any command as root, so the
  interface must not be bridged or routed to a network ([safety.md](safety.md)).
- A healthy boot logs `oqvr-init:` lines: `reached`, `bound <udc>`, `ready: telnet 10.42.0.2`
  ([initramfs.md](initramfs.md#log-lines)). The front LED shows the stage ([led-diag-code.md](led-diag-code.md)).
- **No USB host.** With no UDC after 60 s the init plays a blink code. On a host-driven boot it then resets the
  headset. A headset running on its own carries on without the USB shell. A UDC that no host configures is logged
  after 120 s and the init keeps running: the headset can be reached over Wi-Fi and SSH
  ([userspace.md](userspace.md)), and a host plugged in later still gets the telnet shell if it is on.
- The host dead-man, the battery and heat monitor and the other ways the init returns to Android on its own are in
  [initramfs.md](initramfs.md).

## Returning to Android

Everything is in RAM and nothing is written to the headset's storage, except into the app's volume file when it is
in use. A return to Android is a reset, after which the headset boots Android again. When the volume was made
read-write this boot, the init first unmounts it, flushes the device's cache and removes its mapper devices
([hardware/storage.md](hardware/storage.md#the-read-write-volume)).

**The warm-reset driver.** `drivers/misc/quest2-warm-reset.c` (`kernel/patches/0015-*`) provides
`/proc/oqvr_boot_warm_reset`. Reading it gives `armed` (the driver verified its preconditions) or `refused`. Writing
`r` performs a reset that keeps RAM contents, in this order:

1. Flush the console, disable interrupts and stop the other CPUs, so no CPU is mid-transaction on the PMIC bus.
2. Arm a short watchdog bite as a backstop (2 s by default, parameter `oqvr_boot_bite_ms`).
3. Set the PMIC reset type to warm. These are volatile control registers of the primary PMIC's power-on block, written
   in the sequence the downstream driver uses. Nothing non-volatile or in SDAM is written.
4. Drop `PS_HOLD`.

The same driver can handle panics (`oqvr_boot_on_panic=1`). It also has a boot-stall detector
(`quest2_warm_reset.oqvr_boot_stall_secs=N`, 20-75 s): if the boot has not reached init by then, it prints the stall
site and panics, which warm-resets with `oqvr_boot_on_panic=1`, so the log survives. After the return, read
`/sys/fs/pstore/console-ramoops-0` from Android.

The driver reads the PMIC power-on registers through a minimal path that does not enable the PM8150 child drivers. It
writes only volatile PMIC control registers, never non-volatile memory, charger or gauge registers. It sets no
reboot-mode reason (bootloader, EDL, recovery) and makes no secure-monitor download-mode or debug-image call.

**How the init uses it.** A return is requested by the file `/tmp/oqvr/boot-return` (made by a hold of the power key
in its return window, the menu, the bring-up's storage check, the lobby's fault rule, `tools/dev return-android` or
`oqvr-ssh return`; its first line says who asked and why), or by the monitor. The reason goes to the pstore pmsg zone
as `return: ...`, where the app reads it after the return.
The init writes a marker line to the kernel log, syncs and writes `r` to the proc file. Only the first request goes
on; a second one waits. If the headset is still up 10 s later, the init falls back to the plain watchdog reset, a
cold reset about 30 s later that loses RAM.

**`reboot` and `poweroff`.** The standard path (`reboot`, then PSCI `SYSTEM_RESET2` warm) does not return on this
platform. The call never comes back, and the shutdown sequence has already stopped the watchdog, so the headset stays
dark until a long press of the power button. The initramfs therefore ships no `reboot` or `poweroff` applets, and the
return never goes through them. A plain watchdog bite always works but is a cold reset. A long press of the power
button also works (about 40 s to Android).

## Linux to Linux (no Android round trip)

The initramfs carries a static `kexec`. Once the first Linux boot is up, `tools/dev kexec-self` loads a new kernel
and initramfs with `kexec -s -l` on the running device tree, so the loader's reservations stay. Its `exec` arms the
watchdog (30 s bite) right before `kexec -e`, so a kernel that fails is reset. One Android-to-Linux jump then serves
any number of kernel reloads. A self-kexec takes about 18 s.

## Risks from the shell

`reboot`, `poweroff`, `halt` and sysrq-`b` do not return to Android on this platform. The warm-reset driver does.
Reading secure or arbitrary IOMMU-mapped memory (`/dev/mem`, `phys_to_virt` on such addresses) can reset the device.
See [safety.md](safety.md).
