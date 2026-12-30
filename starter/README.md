# The starter

Starts Linux on a Quest 2 with an unlocked bootloader, without Android and without the app. **It is not usable yet.** On one
headset the probe has run, and a start by hand, both from `fastboot boot`. Linux got as far as its first stage, found no root
image and went back to Android. `auto`, a system image in a partition and the power-on choice have not run on a headset.

The bootloader starts Android's own kernel with this program as its first process, in place of Android. The program does
what the app's launch does, much of which Android's services make necessary and which falls away here, and then hands over
to the [loader](../loader/README.md), which jumps into Linux. The kernel is the headset's own: we never ship it.

## Building

```
starter/build.sh out                          # starter and oqvr-choice, static, arm64
tools/starter-image.py boot.img --starter out/starter --busybox busybox --loaders LOADERS --out starter.img
```

`boot.img` is the headset's own, of the Quest OS version it runs. `LOADERS` is the loader build's directory with
`loaders.json`; only loaders built for that kernel's release go in. The result holds Meta's kernel: keep it to yourself.

## Modes

| Mode | What it does |
|---|---|
| `probe` (the default) | a USB network link with a shell and a report. It cannot start Linux |
| `hand` | the same, and `starter jump` in the shell starts Linux from a system image |
| `auto` | starts Linux by itself |

In `probe` and `hand` it stays until it is told to go. Below 10 % or 3.5 V, or from 59 °C, it switches the headset off;
if the battery gauge cannot be read it cannot do that, and the shell and the report say so. Run `tools/starter-watch.py`
on the PC meanwhile (not beside `auto`): it shows battery, temperature and the link, and restarts the headset when
something is wrong. The PC gets the address 10.42.0.1 on the cable: `telnet 10.42.0.2`, or `nc 10.42.0.2 2300` for the
report. Nobody but that PC is answered, but the shell has no password.

## Starting Linux

1. The board, the display panel and the [system image](../tools/README.md#system-image): each part against its sha256.
2. The loader's self-check: the first loader that accepts the running kernel.
3. The display: one black frame, then off. The bootloader leaves it lit.
4. The memory the secure side holds. "None" is an answer, "not read" ends the start.
5. The device tree, changed as the app changes it.
6. The jump, with the app's parameters.

Every step can end the start, and nothing is changed before the jump but the display. The image's device tree has to be
the one `apk/boot.py` prepares (`system-image.py make --dtb`). Linux finds `oqvr_system=NAME`, the partition's name, on
its command line and takes its root image from there. With a system image in a file there is no such name, and Linux
stops without a root image.

## The power-on choice

`misc` is a partition of its own, 1 MiB, through which Android and the bootloader leave each other messages. It is not
part of the bootloader, and no bootloader partition is ever written. One field at its start decides what starts at
power-on: a request to start `recovery`, where the starter is, or nothing, which is Android. The request counts the
starts that have not come up. Linux sets the count back once it shows its first picture (`oqvr-choice MISC came-up`);
after two that did not come up the starter empties the field and Android starts.

- A request of Android's own, a factory reset for example, goes to Android's own recovery, which carries it out and
  clears it. The starter never changes it. `starter-image.py` keeps that recovery in the image when it is made from
  `recovery`; without one Linux starts and is told (`oqvr_android_request=` on its command line).
- `recovery` started without any request, by volume up or by the app's restart into Linux, is a start of Linux.
- Below 10 %, below 3.5 V or from 54 °C the headset goes off, as Android's kernel does it, and the choice stays. A
  battery that cannot be read: Android.
- A start that cannot be counted is not made, and the headset goes off: a restart would lead to the same place.
- Switched off with a charger the bootloader starts the kernel to charge: the display goes off, and the power key starts
  Linux. The fan stays quiet until something gets hot (Android's driver would keep it off with the display).
- Too hot with a charger in (from 54 °C at a start, from 59 °C while charging) it doesn't go off, since the bootloader
  would only start it again. It waits with the display off and the fan on until the battery is below 54 °C, then goes
  on; a charging start waits for the power key again. It isn't suspended: Android's fan driver stops the fan then.
  Without the charger it goes off.

**This build writes the field in files only and refuses a partition.** So `auto` on a headset can start Linux only while no
request stands.

## Rules it keeps

It opens no watchdog (the kernel feeds the hardware's), mounts no partition, writes none, and reads one only in `hand` and
`auto`. The report leaves the serial number out.
