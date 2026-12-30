# initramfs/

The programs that start the headset, keep it safe while Linux runs and take it back to Android. They run in two stages:

- **Stage 1** is the small initramfs the kernel boots into. It takes over the watchdog, checks what it was given,
  mounts the root image read-only and switches to it. It lasts seconds and has no shell. Any failure returns the
  headset to Android.
- **Stage 2** is the root image ([rootfs/](../rootfs/README.md)). systemd is PID 1 and runs each program here as a unit
  (`meta-oqvr/recipes-oqvr/oqvr-units/files/`).

Licence: GPL-3.0-or-later, except `init.sh`, `oqvr-service`, `oqvr-init-service`, `lib/service.sh` and `build.py`
(GPL-2.0-only). `init.sh` and the services (`oqvr-service`, `oqvr-init-service`, `lib/service.sh`) are derived from the
initramfs init of quest-kexec (<https://github.com/Mac898/quest-kexec>, GPL-2.0, a fork of
<https://github.com/YusufOzmen01/quest-kexec>) and keep its licence.

## Files

Each program's header describes it in full.

| File | What |
|---|---|
| `init.sh` | stage 1's init |
| `oqvr-init-service`, `oqvr-service` | the services of stage 1 and stage 2: status LED, kernel log, the screen between programs, monitor; in stage 2 also the USB link, the dead-man and the power key |
| `oqvr-init-bringup`, `oqvr-bringup` | load the drivers in the order of `bringup.plan` and prepare the rest: stage 1 the display, storage and root image, stage 2 everything else |
| `oqvr-init-return`, `oqvr-return` | the return to Android |
| `parts/` | `oqvr-parts`: reads the headset's own firmware and calibration from Android's partitions, and finds a system in a partition of ours; reads only, mounts nothing |
| `lib/` | what both stages share |
| `bringup.plan`, `plan_repin.py` | the modules in load order with their parameters and conditions; the script pins them to a build |
| `oqvr-client` | starts, stops and watches the streaming client |
| `oqvr-sleep`, `oqvr-sleepkey`, `oqvr-sleepd.c` | sleep on the power key |
| `oqvr-menud.c` | the system menu's backend, a root daemon with a fixed list of actions; also the volume keys and, in a test session started from a PC, its questions to the wearer |
| `oqvr-ctrlcal` | reads the controllers' calibration into RAM |
| `oqvr-wifi.c` | joins, saves and forgets Wi-Fi networks through NetworkManager |
| `oqvr-wifi-ps` | Wi-Fi power saving |
| `oqvr-status`, `oqvr-report` | the state at a glance; a redacted bundle of the logs |
| `klog-patterns` | the kernel log lines that count as faults |
| `build.py`, `busybox-applets.txt`, `busybox.config.fragment` | the archive's builder and its BusyBox |

## How the headset comes up

1. Stage 1 starts the watchdog petter, the LED and the monitor, then the USB network link.
2. It loads the display and storage drivers. Every disk must read as read-only, except the app's own volume file.
3. It checks the root image against the sha256 in the app's manifest and mounts it. It puts the headset's own firmware
   and calibration, sent by the app, into RAM (or reads them from Android's partitions: the setting `own_files`, off by
   default; always on a start without the app), and takes the user's settings from `/etc/oqvr/user`.
4. Stage 2 mounts the read-write volume. A launch by the app returns to Android if that fails. Then it loads the network
   filter, then the GPU, cameras, Wi-Fi, video decoder and audio side by side, and Bluetooth if it is on.
5. The lobby starts as soon as the display, GPU and optics are ready. It joins 6DoF tracking when the cameras are up.

A group that fails stops only itself and what needs it, and is never retried on that boot. A failure of the storage
check, the root image or the archive of the user's files returns to Android. `oqvr-status` shows each stage's result;
where the logs are is in the [developer guide](../docs/developer-guide.md#logs-on-the-headset).

A boot is *autonomous* unless `oqvr_boot_deadman=` is on the kernel command line. With it, a PC drives the boot: only
the safety services, the LED and the USB link start by themselves.

## The monitor

The monitor reads the battery, the thermal zones, the fan, the charger driver and the kernel log every 10 s and writes
nothing to the hardware. It stops the client when the headset gets too hot, and returns to Android when:

- the battery is too low or too hot, or cannot be read
- the chip reaches 115 C, a thermal zone stays hot after the client has stopped, or no sensor on the chip can be read
- charging goes on outside its limits
- the kernel logs a fault: an Oops, a write to the fuel gauge, or a fault of the panel's supply.

With `oqvr_charge_low=on` on the kernel command line, a battery below 10 % that is charging does not end Linux: the client
stops, nothing starts before 15 %, and the battery charges. Without charging, or below 3500 mV, the return follows as always.
Off by default. (not run on a headset yet)

The limits are in the [user guide](../docs/user-guide.md#battery-and-heat) and the rules in `lib/service.sh`. A warning
also shows in the headset. When a PC drives the boot and its heartbeat is fresh, the heat and Oops rules stop the client
but leave the return to the PC.

The SoC watchdog runs all the time. If the kernel, the init or the monitor hangs, nobody feeds it and the headset resets
into Android. The optional dead-man (`oqvr_boot_deadman=SECONDS`, 120 to 3600) does the same when a PC stops sending
heartbeats. How the return itself works is in [docs/booting.md](../docs/booting.md#returning-to-android).

## Sleep

A short press of the power key stops the client, turns the display and fan off and lets the CPUs idle deeply; the next
press wakes the headset. The OpenXR service stays loaded in an idle mode, with the cameras, tracking and the sensor hub
stopped, so the wake is quick. The fan comes back on by itself when the headset gets warm. Games and SteamVR are ended, and
a wake does not start them again.

**Taken off**, the headset falls asleep after 30 s, and wakes when it is put on: the proximity sensor alone keeps running for
that. A game from the games launcher is frozen meanwhile. SteamVR and installed applications keep the headset awake, with the
display dark; after 300 s they are ended and the sleep follows. A sensor that gives no reading counts as worn. The app writes the
setting to `/tmp/oqvr/user/auto_sleep`: `off`, or `on 30 300` with the two times. (not run on a headset yet)

`oqvr_sleep_mode=` on the kernel command line is a comma list. `on` starts the feature; `noled`, `noblank`, `noidle`,
`nocue`, `nofan` and `nodpms` each leave one part out. Three more words, all off by default, are for suspending the system:

| Word | Effect |
|---|---|
| `deep` | asleep on battery, cool and with both radios off, the system suspends for up to 20 s at a time, with charging off. Only the power key wakes the headset then |
| `deeplong` | up to 120 s, once 50 alarms in a row came in time. The watchdog is off meanwhile |
| `keepradios` | leaves Wi-Fi and Bluetooth on, and nothing suspends while they are. Without it `deep` turns them off after 10 minutes asleep, until the wake |

**Holds** keep the 300 s step from ending a program, for work such as a download. A hold has a name, a time limit and a reason,
and counts on battery only from 20 % up. A press of the power key still sleeps and removes all of them:

```sh
oqvr-sleepkey hold take my-download 3600 "copying a game"
oqvr-sleepkey hold list
oqvr-sleepkey hold release my-download
```

One suspend of 20 s has run on a headset. It showed that the panel came back on by itself; the fix has not been tried.

`oqvr-sleepkey status` shows the state, and `oqvr-sleepkey probe` measures what draws power, reading only.

## Building

The Yocto build makes everything here ([docs/building.md](../docs/building.md)). To pack an archive for your own kernel:

```sh
initramfs/plan_repin.py initramfs/bringup.plan modules.tar.gz plan
initramfs/build.py --busybox busybox --bringup-plan plan --boot-modules modules.tar.gz
```

`plan_repin.py` writes your kernel's release and module sha256s into the plan. `build.py` needs a static arm64 BusyBox and
refuses an archive over 2 MiB, the loader's limit. The archive leaves out every BusyBox applet that could write storage
or change the power state (`STRIPPED` in `build.py`).
