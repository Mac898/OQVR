# OQVR Beta v0.5

Released 7 December 2026.

The first public beta. It is for developers: it needs a rooted Android on the headset and a PC that runs a WiVRn
server. Read [safety.md](../safety.md) first. The [user guide](../user-guide.md) covers installing, the app's settings
and day-to-day use.

## What is in it

- A Linux 6.18 kernel with the Quest 2 device tree and the patch series in [kernel/](../../kernel/README.md), and the
  initramfs and root image it runs from. Everything is in RAM; nothing is written to the headset's storage.
- The Android app that launches Linux ([apk/](../../apk/README.md)): options, the Wi-Fi network and root password for
  Linux, an optional SSH key, the version check, the launch, and a report after the return.
- Start-up without a PC: Linux joins the Wi-Fi network, starts SSH if a key was given and starts the WiVRn lobby,
  which finds the PC over mDNS. A "PC address" setting (IPv4 address or host name, optional port, default 9757) adds
  the PC to the lobby's list from its first start, and "Connect automatically" (on by default) connects to it by
  itself, also after a wake from sleep or when a stream ends. The lobby keeps its server list when the client
  restarts.
- The power key puts the headset to sleep and wakes it. A hold of 3 to 6 s returns to Android, and never longer
  ([initramfs.md](../initramfs.md)).
- OpenXR through Monado: 6DoF head tracking from the tracking cameras and the IMU, recentre, floor height and a
  boundary, at 120 Hz.
- Streaming from a PC with WiVRn: HEVC decoded in hardware at 120 fps, audio and microphone.
- Controllers: orientation and inputs, also in the lobby. 6DoF position from their LEDs is experimental. The
  orientation is predicted to the time the application asks for and uses the controllers' factory IMU calibration, with
  the gyro bias learnt only at rest and the tilt re-levelled from the optical poses while tracked; tracking in fast
  play is improved and still experimental. Vibration (on by default) keeps bursts of hits as separate pulses and
  never runs past what the application asked for.
- The compositor runs off the prime core without a fixed frequency floor (utilisation clamp 0-1024); head tracking's
  threads share CPUs 4-5, leaving CPU 6 to the compositor, and CPU 7 stays free for applications
   ([userspace/monado/README.md](../../userspace/monado/README.md)).
- The WiVRn server patches: the server keeps its session while the headset sleeps, makes the headset's speaker the
  PC's default output while it is connected, and plans display times with less wait for a decoder with a long tail
  ([building.md](../building.md#9-the-pc-server)).
- Reports blank IPv6 addresses as well as IPv4 ones (all but the USB link's).
- The hardware in the [support table](../../README.md#status).

## Supported Quest OS and requirements

- Tested: Quest OS on Android 14, build `UP1A.231005.007.A1` (`52056330088900150`), kernel
  `4.19.325-cip124-st8-gca1c761b6064`, with Magisk v30.7 (30700).
- Supported range: Quest OS v76 through v2.10, one loader and helper pair per Android kernel group. The loader checks
  the kernel before it changes anything and refuses one it does not fit. Every build in the range other than the
  tested one is unverified: the app warns and still lets you launch. v74 and older are unsupported.
- Magisk root already on the headset, developer mode and USB debugging, `adb` on the PC.
- A WPA2-personal Wi-Fi network (not WPA3, open or enterprise), and controllers paired in Android beforehand.
- A PC running a WiVRn server built with this release's patches.
- Battery at least 40 % and at most 42 C at launch.

## Install and upgrade

`apk/install.sh open-quest-vr.apk` installs the app; running it again over an install signed with the same key
upgrades it, and `--replace` first uninstalls an app signed with another key. The full steps, the first launch and
uninstalling are in the [user guide](../user-guide.md). The loader is in
[loader/](../../loader/README.md), from [quest-kexec](https://github.com/Mac898/quest-kexec).

The release APK is on the [GitHub release](https://github.com/Mac898/open-quest-vr/releases/tag/v0.5.0) page. Its signing certificate's sha256 is
`84ec458169aadca424399243358f8142628ee662db3f658fd580acf1a727b7a4` (`apksigner verify --print-certs <apk>`);
`apk/install.sh` then checks that the headset installed exactly that file.

## Safety

[safety.md](../safety.md) is the developer hazard list; read it before the first launch. In short: nothing is written
to the headset's storage, its MCU or radio firmware, or the charger and gauge settings, and Linux runs from RAM. The
way back to Android is a 3 to 6 s hold of the power key, never longer. The USB debug shell is off by default; on,
it is a root shell with no password on the USB cable's network link. Heat or a low battery ends a session
([user guide](../user-guide.md#battery-and-heat)).

## Measured

- Latency against the stock system, submit to photon: +1.67 ms with Linux. The measurement could not separate this
  from the stock system's value.
- A 20-minute run on a table: highest temperature 68.9 C, no frames lost.
- The lobby and apps are paced at 120 Hz; HEVC streams at 120 fps decode clean.
- A worn session of about 56 minutes in Linux, about 25 of them streaming Beat Saber (Hard and Expert) from a PC with
  head tracking and controller LED tracking on: the hottest CPU zone reached 73.6 C with the fan at full, the battery
  peaked at about 46 C on the pack gauge and the monitor stopped nothing. The battery went from 95 to 64 %.
- Streaming in that session: 1197 of 1197 frames shown per 10 s window at 120 fps, 0.25 % repeated frames, HEVC
  decode median 4.25 ms (99th percentile 12.6 ms), about 128 Mbit/s received.
- Power from the battery gauge: rendering at 120 Hz (lobby or streaming) about 1.75 A (7.3 W); the panel black with
  the headset off the face about 1.0 A (4.4 W); soft sleep about 0.32 A (1.35 W).

## Known issues and limits

- The panel has one mode, 120 Hz. Applications can run at 60 or 40 fps under the 120 Hz compositor.
- The GPU has no preemption beyond level 0. A client that needs more than about 3 ms of GPU time per frame makes the
  compositor miss refreshes.
- H.264 decode shows picture artefacts.
- Controller position tracking is experimental: it can still lose tracking in very fast play and is weak when a controller
  is close to the headset or held low (most losses happen more than about 30 degrees below eye level). Orientation does
  not depend on it.
- The lobby finds a PC over mDNS only on the same subnet; the "PC address" setting covers
  that case. With "Connect automatically" on, the lobby tries that address every 5 s until the PC answers.
- Bluetooth is not enabled, so there is no controller pairing and no Bluetooth audio.
- There is no IPv6; streaming uses IPv4.
- Charging with Linux running is capped at 0.5 A and can be less than the load, so the battery can still drain.
- A thin line in the stream can shimmer or show gaps.

## Reporting problems

Report problems on the FreeXR Discord with the app's report ("Download report") and the Quest OS build string. For a
build other than the tested one, the build string and the report show whether it works.
