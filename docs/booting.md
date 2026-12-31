# Booting Linux and returning to Android

The Quest 2's bootloader is locked. Linux therefore starts from a running, rooted Android: a kernel module, the
[loader](../loader/README.md), puts a new kernel into memory and jumps into it without a reset. The app does this at each
launch ([apk/](../apk/README.md)); the scripts in [kexec/](../kexec/README.md) do it from a PC with a kernel of your own.
Rooting is out of scope for this repository.

This page is for people who work on the kernel, the loader or the return. The image after the jump is described in
[initramfs/](../initramfs/README.md) and [rootfs/](../rootfs/README.md).

## What the kernel finds

- **Entry**: the arm64 boot protocol, on CPU 0 with the MMU off, at EL1, so there is no KVM. Other CPUs start through
  PSCI. The kernel with its BSS may take 48 MiB, the device tree 2 MiB and the initramfs 2 MiB.
- **Nothing was reset.** The secure monitor, power controller, SMMU and remote processors carry on as Android left them.
  So the device tree leaves many blocks off, the command line keeps clocks, power domains and regulators on, and the
  SMMU runs in an [inherit mode](hardware/smmu.md).
- **Reserved memory.** The loader adds reservations to the device tree for memory the secure side still owns. They must
  stay in the tree any later kernel gets.
- **Download mode.** Mainline's secure-monitor driver would set the next reset to a full memory dump. Patch `0006` skips
  that write.
- **Watchdog.** With `watchdog.open_timeout=90`, a kernel that never reaches the init is reset into Android after about
  90 s.
- **Log.** The kernel keeps its console and a crash dump in a part of RAM that survives a warm reset and that Android
  neither shows nor overwrites. The app reads it after the return ([logs](developer-guide.md#logs-on-the-headset)).

The command line is [apk/cmdline.txt](../apk/cmdline.txt). The init reads these parameters of its own:

| Parameter | Effect |
|---|---|
| `oqvr_boot_deadman=SECONDS` | a PC drives the boot: without its heartbeat the headset resets |
| `oqvr_boot_console=login` | the USB shell asks for root's password |
| `oqvr_charge_low=on` | below 10 %, a battery that is charging keeps Linux running, without a program, until 15 %. Off by default |
| `oqvr_sleep_mode=on` | the power key's sleep; `on,deep` adds short system suspends |

## The USB link

The headset is a USB network adapter (NCM, `1d6b:0105`, host MAC `02:51:4b:58:00:01`) with the address `10.42.0.2`, and
gives the PC `10.42.0.1`. Linux, macOS and Windows 11 have the driver. `telnet 10.42.0.2` is **a root shell without a password**
([safety](safety.md#the-usb-shell-is-root-without-a-password)). A launch from the app starts it only if "USB debug shell"
is on; other boots always do. It answers the PC's address 10.42.0.1 only.

A healthy boot logs `oqvr-init: ready: telnet 10.42.0.2`. If no USB controller appears within 60 s, the front LED blinks
a [code](led-diag-code.md).

## Returning to Android

The return is a warm reset: RAM keeps the log, and Android boots as after any restart. These ask for it: holding the
power key, the system menu, the battery and heat monitor, `tools/dev return-android`, and `oqvr-ssh return`. The first one
wins and leaves its reason where the app can show it. Before the reset, Linux ends Bluetooth and games, and unmounts and
closes the [read-write volume](hardware/storage.md#the-read-write-volume).

- `drivers/misc/quest2-warm-reset.c` (patch `0015`) does the reset. It sets the PMIC's reset type to warm and drops
  `PS_HOLD`, with a watchdog bite as a backstop. It writes only volatile registers and never a reboot reason.
- If the return program fails, the kernel panics, which also ends in a warm reset
  (`quest2_warm_reset.oqvr_boot_on_panic=1`). A stalled boot does the same (`oqvr_boot_stall_secs`).
- The driver turns a power-off by the kernel into the same reset. The thermal core asks for one when a critical trip (115 C)
  finds no return program, or when the headset is still up 60 s later. This way out does not close the volume; its journal
  is replayed at the next open.
- **Never use `reboot`, `halt` or sysrq-`b`.** They do not return on this headset: it stays dark until a long press of the
  power button, about 40 s. The initramfs leaves `reboot`, `halt` and `poweroff` out.
