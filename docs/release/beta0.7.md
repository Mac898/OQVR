# OQVR Beta v0.7

**0.7.0 is not released yet.** These notes describe its pre-releases.

This release turns the VR programs into packages, sets up more from inside the headset and starts with a screen you can
read. It is a beta for developers and needs a rooted Quest 2. Read [safety.md](../safety.md) before you install it, and
the [user guide](../user-guide.md) for how to use it.

- [New features](#new-features)
- [Changes and fixes](#changes-and-fixes)
- [Written, but off](#written-but-off)
- [Known issues](#known-issues)
- [What was tested](#what-was-tested)
- [Supported Quest OS and requirements](#supported-quest-os-and-requirements)
- [Install and upgrade](#install-and-upgrade)
- [Unlocked headsets](#unlocked-headsets)

## New features

Some of these have not run on a headset yet: [what was tested](#what-was-tested).

- **The system menu has tabs** on the left.
- **Steam Link's PC** is set and changed in the headset. While no video comes, the menu says what to check on the PC.
- **A volume slider**, and the floor moves up or down in steps of 1 cm.
- **The headset's volume buttons** change the level by 3 dB a press.
- **90 and 72 Hz** for applications. The display stays at 120 Hz.
- **The menu shows** the version, a clock and whether the battery is charging, and makes a report.
- **The controllers' batteries** are in the menu, with a notice at 20 %.
- **A start screen** lists the steps of the start in place of the kernel log, and says why a session ended. While the
  programs are installed it counts them.
- **Wi-Fi is joined from the menu**: WPA2, WPA3, open and enterprise networks. The app now brings only networks that
  Android has saved; typing one there is gone.
- **Packages.** The VR programs are packages in one folder, and you can add your own from a root shell
  ([how](../packages.md)). The first start of a release installs its packages.
- **Updates of the programs** from the menu's Updates page, all or one by one ([how](../user-guide.md#updates)). The system
  itself is still updated with a new app.
- **Connect to PC** in the menu shows a shared folder of the headset in the PC's file manager
  ([how](../user-guide.md#files-from-the-pc)).

## Changes and fixes

- **Linux needs the read-write volume.** A launch without one offers to create it (10 GiB). An existing volume stays in use.
- Steam Link and SteamVR started from the menu no longer end after one hour.
- Linux starts sooner: the lobby's program runs about 7 s after the kernel's start, in place of 14 to 16 s. The first
  start of a release takes longer, as it installs the programs.
- Steam Link from the menu connects again by itself when the PC goes silent.
- The controllers' pointer and beam come from the grip, the same way for both hands.
- Controller tracking takes back a hand sooner after fast movements and radio gaps.
- The lobby keeps 120 frames per second when you look straight down (measured on a table). A controller held in front
  of the lobby's panel is now drawn behind it.
- The learned eye height stays right after you have sat down or moved the floor.
- Plugging in the cable no longer ends charging until the next start of Linux, which was seen once. The fix has not met
  that case on a headset yet.
- The USB network link uses NCM in place of ECM. Windows 11 should have the driver, which is not tested.
- A launch stopped by Android's secure memory says so, and what to do.
- The second step of the SteamVR import unpacks only what it needs.
- Headsets with an SK hynix HN8T05BZGKX015 storage chip: Linux now power-cycles the chip at the start, so it finds its
  storage.
- The app is named OQVR in the headset's library.

## Written, but off

Seen on a table only:

- Charging at 0.70 A ([device tree properties](../hardware/power-thermal.md#charger)).
- Steam Link in one GPU pass, with a finer lens mesh: about a quarter less GPU work
  ([switches](../../userspace/steamlink/README.md#steamvr-on-the-headset)).
- USB at SuperSpeed ([speeds](../hardware/sensors-connectivity.md#usb)).

Never run on a headset:

- Charging at 1.80 A, and above 4.10 V.
- WiVRn in one GPU pass, 10-bit pictures in Steam Link, and a white point correction.
- The GPU's clock chosen from each frame's deadline, and the second eye drawn while the first is shown.
- The games that the headset's own Steam has installed, in the Programs list. This needs a build with the
  [games image](../../userspace/games/README.md#steams-own-games).

## Known issues

**Steam Link**

- SteamVR on the PC sometimes stops sending in mid-stream. Restart SteamVR on the PC.
- The stream is **not encrypted**, and the PC accepts any device on its network. Use it only on a network you trust
  ([setup](../../userspace/steamlink/README.md#steam-link)).
- A few frames are dropped, up to about 2 %. Sound can come slightly late.
- The microphone is not sent to the PC.
- The colours go magenta and green while an overlay of the headset's own SteamVR is shown.

**Everything else**

- The headset charges at 0.5 A at most, so the battery can drain with the cable in. Charge it in Android.
- Sleep is not a power-off. The battery lasts hours, not days.
- Position can be lost in very fast play, close to the headset, or with a controller held low.
- A controller went silent once in a game, with a good battery. It came back only after a return to Android and some
  minutes without its battery.
- The boundary can appear when tracking jumps, though you have not moved.
- New controllers can't be paired in Linux. Pair them in Android.
- The floor is assumed to be 1.60 m below your eyes when you put the headset on. If it is wrong, use
  [Set floor](../user-guide.md#the-floor).
- SteamVR on the headset makes only 36 to 40 new frames per second in its test scene.
- A sound output chosen in the menu applies only once the lobby starts again.
- Automatic sleep closes SteamVR, Steam Link and applications after 5 minutes without saving. The power key closes them at
  once.
- H.264 video shows errors in the picture. Use HEVC, the default.
- SSH and streaming use IPv4 only.
- A Wi-Fi network that uses the addresses 10.42.0.x is refused, because the headset's USB link uses them. Change the
  router's range.
- If Android does not show up on USB after the return, unplug the cable and plug it in again.

## What was tested

One headset, on Quest OS `UP1A.231005.007.A1`, with pre-releases of this version. Not every pre-release had every test.

| | On a table | Worn, by one person, once |
|---|---|---|
| Start, sleep and wake, return to Android | works | works |
| The programs' packages: installed at the first start, kept, replaced by the next pre-release's | works | |
| Your own package | one small test package installs and runs | |
| Opening the system menu | works | every tab is readable. The volume slider did not work; its fix is not tried |
| Set floor, floor steps, controller beams, tracking with fast swings | | work |
| The boundary | | its wall was seen in time |
| The network that the app brings | joined | joined |
| 90 and 72 Hz | 90.7 and 72.6 new frames per second | |
| Steam Link to SteamVR on a PC, without a game and with SUPERHOT VR | video for the whole run | |
| Steam Link with Beat Saber | | good at first, then it stuttered while the PC was busy with other work |
| USB network link | 39 MB/s to the headset, 44 MB/s to the PC | |

**Never run on a headset:** the volume buttons' new effect, joining a network from the menu, updates of the programs, Connect
to PC, Steam Link's reconnecting, the controllers' batteries in the menu, the new eye height after sitting, Bluetooth keyboards
and mice, the view of the room, hand tracking and games on the headset. What worn runs of earlier releases showed is in
[beta0.6](beta0.6.md#what-was-tested).

## Supported Quest OS and requirements

- Tested: Quest OS on Android 14, build `UP1A.231005.007.A1` (`52056330088900150`), kernel
  `4.19.325-cip124-st8-gca1c761b6064`, with Magisk v30.7.
- Quest OS v76 to v2.10 should work. The loader checks the kernel before it changes anything, and the app warns on builds
  it was not tested on. v74 and older are unsupported.
- Working root (`su`), developer mode, USB debugging, and `adb` on the PC.
- A Wi-Fi network (WPA2, WPA3, open or enterprise), and controllers paired in Android.
- A PC with a WiVRn v26.11 server, best [this project's](../building.md#5-the-pc-server), or with SteamVR for Steam Link.
- At launch, a battery of at least 40 % and at most 42 C.

## Install and upgrade

`apk/install.sh open-quest-vr.apk` installs the app, also over beta0.6; the settings stay. Released APKs are on the
[releases page](https://github.com/Mac898/OQVR/releases). Their signing certificate's sha256 is
`84ec458169aadca424399243358f8142628ee662db3f658fd580acf1a727b7a4`.

The [FAQ](beta0.6.md#faq) of beta0.6 still applies.

## Unlocked headsets

Starting Linux without Android and without the app is being written. **It is not usable yet; don't try it on a headset you
need.**

- The [starter](../../starter/README.md) runs on a headset with an unlocked bootloader. Started by hand from a PC, it got
  Linux as far as its first stage, which found no root image and went back to Android.
- The [web installer](../../installer/README.md) checks and backs up, but can't install anything. It has not been used with a
  headset.
- The PIN, the encrypted storage and the choice between Android and Linux at power-on have run on files only.

## Reporting problems

Report problems on the FreeXR Discord with the app's report ("Download report") and the Quest OS build string.
