# OQVR Beta v0.6

Not released yet: the last tests are running.

For developers: it needs a rooted Android on the headset. Read [safety.md](../safety.md) first. Installing, the settings and
day-to-day use are in the [user guide](../user-guide.md). What works in general is in the [status table](../../README.md#status).

## New since beta0.5

- **Steam Link**, from the system menu, beside WiVRn. The PC sees Quest 2 Touch controllers. Experimental.
- **SteamVR on the headset itself**, imported by the app from Valve's download. Experimental, with few new frames per
  second.
- **Bluetooth**: headphones, gamepads, keyboards and mice, paired from the system menu.
- **The system menu** on the right Meta button, warnings inside the headset, and WayVR for windows over the lobby.
- **Programs**: installed applications, started from the menu.
- **Sleep when the headset is taken off**, and a quicker wake.
- **A read-write volume** of 10 GiB, optional: pairings, settings, installed applications and logs outlive the session. Linux
  writes to it on Android's storage itself. A fault could damage Android's data and at worst need a factory reset: **back up
  first**. It can be used on every supported Quest OS version, and has been tested on one.
- **A boundary**: a circle of 1 m. Do not rely on it for your safety.
- **Heat limits like Android's**: a hot processor is slowed down first, and streams stop only at 110 C.
- **The speaker** has limiters that protect it and a tuning chosen by ear.
- **Security**: the streaming client, SteamVR, WayVR and applications run in sandboxes as users without privileges. The network filter
  is on, and the USB root shell is off by default.
- WiVRn v26.11, Linux 6.18.55, and a Yocto build that makes everything with one command.

## What was tested

One headset, on Quest OS `UP1A.231005.007.A1` (`52056330088900150`).

| | Result |
|---|---|
| Steam Link, 120 Hz | streamed for ten minutes without a stall. This version has not been worn yet |
| An OpenXR application on the headset at 120 Hz | works: 119.8 new pictures per second |
| Coming back to the lobby after a stream | works: ended from the PC, from the menu and by sleep, held in the hands |
| Bluetooth headphones over Wi-Fi and Bluetooth together | paired from the menu, reconnected; the PC's sound plays on them |
| Sleep on the power key and wake | works; about 1.1 W asleep |
| Falling asleep when taken off, waking when put on | works, tried by covering the sensor by hand |
| Return to Android | works; Android is back after about a minute |
| Importing SteamVR on the headset | not run |
| The Programs list | works: shows Steam Link and SteamVR, and starts SteamVR (its home is empty) |

**Built, but never run on a headset:** the boundary, keyboards and mice, the room view through the
cameras, suspending the system, hand tracking and games. The clock limits for a hot chip have not been reached.

## Supported Quest OS and requirements

- Tested: Quest OS on Android 14, build `UP1A.231005.007.A1` (`52056330088900150`), kernel
  `4.19.325-cip124-st8-gca1c761b6064`, with Magisk v30.7.
- Quest OS v76 to v2.10 should work. The loader checks the kernel before it changes anything, and the app warns on every
  build but the tested one. v74 and older are unsupported.
- Working root (`su`), developer mode, USB debugging, and `adb` on the PC.
- A Wi-Fi network with a WPA2 passphrase, and controllers paired in Android.
- A PC with a WiVRn v26.11 server, best [this project's](../building.md#5-the-pc-server), or with SteamVR for Steam Link.
- At launch, a battery of at least 40 % and at most 42 C.

## Install and upgrade

`apk/install.sh open-quest-vr.apk` installs the app, also over beta0.5; the settings stay. **Update the PC's WiVRn server
together with it**: a v26.9 server refuses this release's client.

The APK is on the [GitHub release](https://github.com/Mac898/OQVR/releases/tag/v0.6.0) page. Its signing certificate's
sha256 is `84ec458169aadca424399243358f8142628ee662db3f658fd580acf1a727b7a4`.

## Measured

- A worn session of beta0.5 with a WiVRn stream at 120 fps and tracking on: the hottest CPU zone reached 73.6 C, the battery 46 C,
  and the battery went from 95 to 64 % in 56 minutes.
- Light sleep: about 270 mA from the battery (1.1 W).
- Steam Link, with a simulated turn of the head: the stream's picture trails the head by about 1 ms, like a scene
  drawn on the headset.
- Steam Link, not worn, 60 and 90 s streams: about 0.5 to 1.5 % of the frames were not shown in most runs, 4 % in one.

## Known limits

- **Steam Link** drops frames now and then. Its stream is not encrypted ([setup](../../userspace/steamlink/README.md#steam-link)).
- **Steam Link, connecting again**: restart SteamVR on the PC first. A reconnect to a running SteamVR gave a poor stream.
- **Steam Link's colours** are wrong (magenta and green) while an overlay of the headset's own SteamVR is shown. The PC's own
  menu is part of the stream and is not affected.
- **The floor** is taken to be 1.60 m below your eyes each time you put the headset on. If it is off, use "Set floor" in the
  lobby: touch the floor with a controller and pull its trigger. Steam Link keeps a floor set this way.
- **SteamVR on the headset** makes 36 to 40 new frames per second in its test scene at full size.
- If Android does not appear on USB after the return, replug the cable.
- **Charging** is at most 0.5 A, up to 4.10 V, so the battery can drain with the cable in.
- **Sleep is not a power-off**: the system does not suspend by itself, and the battery lasts for hours, not days.
- Closing SteamVR, a game or an application by sleep does not save anything.
- Controller positions can be lost in very fast play, close to the headset and held low. Linux cannot pair controllers.
- A sound output chosen in the system menu applies only when the lobby starts again. For Bluetooth headphones choose it in the
  app, before you start Linux.
- H.264 shows picture artefacts; use HEVC.
- IPv4 only. WPA3, open and enterprise Wi-Fi networks do not work.
- If a boot has no sound, start Linux again. The driver now retries, and the retry has worked in one boot that needed it.

## Reporting problems

Report problems on the FreeXR Discord with the app's report ("Download report") and the Quest OS build string. On a
build other than the tested one, they show whether it works.
