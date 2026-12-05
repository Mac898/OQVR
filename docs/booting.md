# Booting the kernel and returning to Android

The Quest 2's bootloader is not unlocked. This project boots mainline Linux from a running, rooted Android
system with **quest-kexec**, a kernel module that loads a new kernel and jumps into it without a reboot. The
loader is published separately (GPL-2.0): upstream <https://github.com/YusufOzmen01/quest-kexec>, and the
fork used here <https://github.com/Mac898/quest-kexec>. How the loader works and how the headset is rooted
are covered there and are out of scope for this repository.

This page describes what you give the loader, what the kernel expects from it, what you get after the jump,
and how the kernel side returns to Android.

## What you need

1. A Quest 2 in rooted Android with adb working (`adb shell id` reports `uid=0`).
2. The three boot inputs, built by this repository:
   - `Image`: the mainline 6.18 arm64 kernel image. It is built with text offset 0 (a normal upstream arm64
     image) and must stay small: the loader's staging window limits kernel plus BSS to about 48 MiB.
   - the device tree blob for `sm8250-oculus-hollywood`;
   - the initramfs, a gzip newc cpio of **at most 2 MiB** (see [initramfs.md](initramfs.md)).
3. A USB cable to a Linux host and the loader fork. Use the fork's capture, prepare and run steps to stage the
   three inputs and jump.

## What the kernel expects from the loader

At a high level:

- **Entry state.** The kernel is entered at EL1 (not EL2: no KVM), MMU off, on CPU 0 only, with the DTB
  address in `x0`, as in the arm64 boot protocol. Secondary CPUs come up through PSCI (`enable-method =
  "psci"`, method `smc`).
- **Warm handoff.** The firmware side (secure monitor, RPMh, the SMMU, remote processors) was not reset. The
  kernel inherits it. This is why the device tree leaves many blocks disabled, why the command line keeps
  clocks, power domains and regulators that Android left on (the `*_ignore_unused` parameters), and why the apps
  SMMU is handled in an "inherit" mode ([hardware/smmu.md](hardware/smmu.md)).
- **Power-domain votes.** The RPMh power domains still carry Android's votes, which the remote processors and
  DDR depend on. The kernel leaves the domains it never voted for as they are
  ([hardware/power-thermal.md](hardware/power-thermal.md) section 2).
- **Secure monitor.** The mainline SCM driver writes a download-mode setting when it probes; without a
  `qcom,dload-mode` property its fallback value selects a full memory dump on the next reset. The project's
  patch (`kernel/patches/0006-*`) skips that write unless the DT carries `qcom,dload-mode`, which this DTS does
  not, so the setting stays as Android left it. The patch also queries the wait-queue service before use, builds
  the QTEE probe only with `QCOMTEE` and logs the remaining boot calls in one line. The SCM driver is built in;
  `driver_async_probe=qcom_scm` moves its probe to a worker thread so a hang there is caught and logged.
- **Reserved memory.** The loader adds no-map reservations to the DTB for memory the secure side still owns.
  The kernel has to honour them, so they must stay in the DTB it is given.
- **Watchdog.** The SoC watchdog state at entry depends on the loader's parameters. The project kernel keeps
  the watchdog node enabled and built in, and the init takes the watchdog over as its first act. With a
  `watchdog.open_timeout` of 90 s on the command line, a kernel that never reaches init is reset by the
  watchdog about 90 s after entry, so a stalled boot returns to Android instead of hanging.
- **Log retention.** The kernel writes its console to a ramoops region in RAM. A warm reset keeps it, so
  Android can read it afterwards (see "Returning to Android").

### Command line

The kernel command line is built by `tools/dev kexec-self` (see its `--cmdline` option) for Linux-to-Linux
reloads, and by the loader for the first jump. It covers the init (`rdinit=`), the `*_ignore_unused` options,
console and log-buffer settings, `panic=10` (a warm restart together with the warm-reset driver's `oqvr_boot_on_panic`
option), the watchdog open-timeout, and `driver_async_probe=` for the two probes that talk to firmware, so a
hang there is caught by the stall detector and leaves a log. The full line and the module parameters are in
[kernel/README.md](../kernel/README.md). The init's own parameter is `oqvr_boot_deadman=SECONDS`, which turns on the
host dead-man (below).

## After the jump

- The init (`initramfs/init.sh`) creates a USB gadget: **USB Ethernet (ECM), `1d6b:0105`**, fixed
  MAC addresses (host `02:51:4b:58:00:01`, device `02:51:4b:58:00:02`). The host interface name is assigned by
  your system (often `enx02514b580001`) but is stable.
- The headset is `10.42.0.2`; the host side is `10.42.0.1` (the headset runs a DHCP server with a single
  lease).
- The shell is **telnet**: `telnet 10.42.0.2 23` gives a **root shell with no password and no
  authentication**. A launch from the Android app starts it only if the app's "USB debug shell on Linux" option is
  on; other boots always start it. It listens on the USB link address only. Anyone who can reach that link can run any command
  as root, so the interface is not meant to be bridged or routed to a network. See [safety.md](safety.md).
- A healthy boot logs `oqvr-init:` lines: `reached`, `bound <udc>`, `ready: telnet 10.42.0.2`
  ([initramfs.md](initramfs.md) lists them). The front LED shows the stage: red while the init waits for a UDC,
  green once the gadget is bound, a green heartbeat once the host configured it, and **white** once an SSH server runs (and telnetd, if the shell is on) ([led-diag-code.md](led-diag-code.md)); with the power-key sleep's LED switch on, a slow
  blue blink while asleep ([initramfs.md](initramfs.md)).
- **No USB host.** The kernel has no UDC after 60 s: the init plays a blink code and resets the device. A UDC
  that no host ever configures is logged after 120 s and the init keeps running; the headset can be reached
  over Wi-Fi and SSH ([userspace.md](userspace.md)), and a host plugged in later still gets the telnet shell if it is on.
- **Dead-man timer.** Off unless the command line has `oqvr_boot_deadman=SECONDS` (clamped to 120-3600). When it is
  set, the init resets the headset through the hardware watchdog that many seconds after the last heartbeat from
  the host, or after boot if none ever arrives. `tools/dev heartbeat` writes the target's uptime to
  `/tmp/oqvr/boot-heartbeat`.
- **The monitor.** The init reads the battery, the thermal zones, the fan, the charger status and the kernel-log
  fault counters every 10 s. It stops the streaming client at 58 C battery (a warning at 53 C), and returns the headset to Android
  through the warm reset described below (where it can charge and cool) after three reads in a row below 25 % or
  above 59 C, on heat that stays without the client, on blind sensors, on charging outside the driver's guard, on a
  gauge write attempt, a panel supply fault or a kernel Oops ([initramfs.md](initramfs.md)). This is what ends a
  session on an untethered headset, with no host and no dead-man.

## Returning to Android

Everything is RAM-only; nothing is written to the headset's storage. A return to Android is a reset, and
afterwards the headset boots Android again.

**The warm-reset driver.** `drivers/misc/quest2-warm-reset.c` (`kernel/patches/0014-*`) provides
`/proc/oqvr_boot_warm_reset`. Reading it gives `armed` (the driver verified its pre-conditions) or `refused`.
Writing `r` performs a reset that **keeps RAM contents**, in this order:

1. flush the console, disable interrupts and stop the other CPUs, so no CPU is mid-transaction on the PMIC bus;
2. arm a short watchdog bite as a backstop (2 s by default, parameter `oqvr_boot_bite_ms`);
3. set the PMIC reset type to *warm* (volatile control registers of the primary PMIC's power-on block: a
   register write sequence copied from the downstream driver, not a non-volatile or SDAM write);
4. drop `PS_HOLD`.

The same driver can handle panics (`oqvr_boot_on_panic=1`) and has a boot-stall detector
(`quest2_warm_reset.oqvr_boot_stall_secs=N`, 20-75 s): if the boot has not reached init by then it prints the stall
site and panics, which warm-resets with `oqvr_boot_on_panic=1`, so the log survives. After the return, read
`/sys/fs/pstore/console-ramoops-0` from Android.

The driver reads the PMIC power-on registers through a minimal path that does not enable the PM8150 child
drivers. It writes only volatile PMIC control registers, never non-volatile memory, charger or gauge registers,
sets no reboot-mode reason (bootloader, EDL, recovery) and makes no secure-monitor download-mode or debug-image
call.

**How the init uses it.** A return request is the file `/tmp/oqvr/boot-return` (made by `tools/dev return-android` or
`oqvr-ssh return`), a return-window press of the power key, or a return by the monitor. The init writes a marker line to the kernel log, syncs, and
writes `r` to the proc file. Only the first request goes on; a second one waits. If the machine is still up 10 s later it falls back to the plain watchdog reset
(about 30 s later, a cold reset: RAM is lost).

**`reboot` and `poweroff`.** The standard path (`reboot`, then PSCI `SYSTEM_RESET2` warm) did not return on this
platform: the call never came back and the watchdog had already been stopped by the shutdown sequence, so
the device sat dark until a long power-button press. The init therefore does not ship `reboot`/`poweroff`
applets, and the return never goes through them. A plain watchdog bite always works but is a cold reset.
Long-pressing the power button also works (about 40 s to Android).

## Linux to Linux (no Android round trip)

The initramfs carries a static `kexec`. Once the first Linux boot is up you can kexec a new kernel from it
(`kexec -c --dtb ...`), keeping the loader's reservations in the DTB. That avoids a round trip through Android
for each kernel: one Android-to-Linux jump, then reload kernels from Linux (`tools/dev kexec-self`; a
self-kexec takes about 18 s). A failed kernel is reset by the watchdog if one is armed before the jump.

## Risks from the shell

`reboot`, `poweroff`, `halt` and sysrq-`b` do not return to Android on this platform (see above); the
warm-reset driver does. Reading secure or arbitrary IOMMU-mapped memory (`/dev/mem`, `phys_to_virt` on such
addresses) can reset the device. See [safety.md](safety.md).
