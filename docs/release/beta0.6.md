# OQVR Beta v0.6

This release adds Steam Link, Bluetooth and a menu inside the headset. It is a beta for developers and needs a rooted
Quest 2. Read [safety.md](../safety.md) before you install it, and the [user guide](../user-guide.md) for how to use it.

- [beta0.6.1](#beta061)
- [New features](#new-features)
- [Improvements](#improvements)
- [Fixes](#fixes)
- [Known issues](#known-issues)
- [FAQ](#faq)
- [What was tested](#what-was-tested)
- [Supported Quest OS and requirements](#supported-quest-os-and-requirements)
- [Install and upgrade](#install-and-upgrade)

## beta0.6.1

A fix release for beta0.6. The rest of this page is about both.

**Fixes**

- **Black screen on some headsets.** Quest 2 displays come from different makers, and beta0.6 could only start one of
  them. Linux now also has the commands for BOE and JDI displays and picks yours by itself. Not tried on such a headset
  yet: please report how it goes.
- **Steam Link that does not start.** When the video decoder does not answer at the start of Linux, it is started again.
- **No Wi-Fi after some starts.** The Wi-Fi chip could come up without the memory it needs.
- If the decoder or the Wi-Fi chip still fails, the lobby says so.
- **A wrong floor height no longer stays** until Linux starts again.

**Changes**

- **Floor in the system menu**, over any application: set it with a controller, or reset it.
- The system menu is tidied up: buttons in groups, Close at the top right.
- The sound level you set is remembered. The speaker starts at -15 dB, louder than before.

**Update by hand.** The Updates page of beta0.6 does not show this release. Install the new app over the old one; the
settings stay. The WiVRn server on the PC stays as it is.

## New features

**Steam Link and SteamVR**

- **Steam Link** streams SteamVR games from your PC at 120 Hz, with sound and vibration. Start it from the menu in the
  headset. The PC sees normal Quest 2 Touch controllers. Experimental.
- **SteamVR on the headset itself.** It runs, but too slowly for games so far. Experimental.
- **SteamVR import.** SteamVR isn't part of the app. You download Valve's Steam Frame image, and the app takes SteamVR from it.

**In the headset**

- **System menu** on the right Meta button, over any application: battery, Wi-Fi, volume, sound output, microphone,
  Bluetooth, boundary, sleep, updates and the return to Android. Hold the button to recentre.
- **Warnings in view** for heat, a low battery and paused charging.
- **Programs**: a list of installed applications in the menu. Windows open beside the lobby through WayVR.
- **Boundary**: a wall appears when you get near the edge of a 1 m circle. It knows nothing about your room, so do not rely
  on it for your safety. Not tried on a headset yet.
- **Update check** in the menu. It asks GitHub only when you press the button.

**Bluetooth**

- Pair headphones, gamepads, keyboards and mice from the menu. Experimental.
- During a WiVRn stream, gamepads, keyboards and mice go to the PC.

**Sleep and storage**

- **Automatic sleep** after 30 seconds off your head. The headset wakes when you put it back on.
- **Storage for Linux**, optional: a 10 GiB file that keeps pairings, settings, applications and logs between sessions. Linux
  writes to it on Android's own storage. A fault could damage Android's data and at worst need a factory reset, so **back up
  first**.

## Improvements

**The app**

- New landscape layout with shorter text and a checklist that shows what is ready to launch.
- The settings survive removing and reinstalling the app.
- New settings: rendered size, low-delay sound, automatic bitrate, Wi-Fi power saving and Wi-Fi country.
- After a return, the app says why the last session ended.

**Picture and tracking**

- The picture adjusts when you move the lens slider. Before, the position was read once at the start.
- An application that can't hold 120 frames per second drops to 90 or 72. Before, it fell to 60.
- The compositor starts a little earlier, so fewer frames arrive late.
- Head tracking and the cameras use less processor time.
- A floor height you set is kept from one application to the next.

**Streaming with WiVRn**

- Updated to WiVRn v26.11. **Update the server on the PC too.**
- The lobby notices a lost connection within a second, says so, and reconnects when the PC is back.
- The bitrate can drop by itself when the headset falls behind (off by default).

**Heat, battery and sound**

- A hot processor slows down first, as in Android. Streams stop at 110 C, not at 90 C.
- The session ends at 10 % battery or 3.5 V, not at 25 %.
- Charging pauses when the battery or the charger is hot, and starts again by itself.
- The speaker has a protective limiter and better tuning.

**Security**

- The streaming programs, SteamVR and applications run in sandboxes, without administrator rights.
- Programs on the headset are kept away from the USB root shell, which stays off unless you turn it on.

**For developers**

- One Yocto command builds everything, and the loader is now part of this repository.
- Several OpenXR applications can share the headset through Monado's service.
- Build options for hand tracking, games on the headset and a view of the room through the cameras. All are off and untested.

## Fixes

- **Throwing and punching work.** Games were never told how fast your hands move, so punches did not land, throws failed and
  hands trailed behind in quick movements.
- **Vibration no longer stops for the whole session** after a controller loses its radio link for a moment.
- **No sound after some starts:** Linux now tries again when the sound chip does not answer.
- **Silence after a sound restart:** a restarted stream could stay silent for five seconds or more.
- **Head tracking** no longer resets over and over when the headset lies still or sees nothing to track, and drifts less at rest.
- **Controller tracking** recovers when a controller drops out and comes back, and works with only one controller on.
- **The video decoder** no longer hangs when a stream starts or changes its size.
- **Storage not found on some headsets:** Linux now waits longer for slow storage chips. Not confirmed on such a headset yet.
- **Newer Quest OS versions (v2.5 and later):** support for their controller tracking commands. Not tested yet.
- **WiVRn:** a server you added by hand is no longer replaced by one found on the network, a server without version information
  no longer crashes the lobby, and the lobby's window stays where it is.

## Known issues

**Steam Link**

- **In beta0.6, Steam Link now and then does not start** (about 1 of 75 starts of Linux). Return to Android and start Linux
  again, or update to beta0.6.1.
- **Restart SteamVR on the PC before you connect again.** Reconnecting to a running SteamVR can give a poor stream.
- The stream is **not encrypted**, and the PC accepts any device on its network. Use it only on a network you trust
  ([setup](../../userspace/steamlink/README.md#steam-link)).
- A few frames are dropped, up to about 2 %.
- Sound can come slightly late, for example when you cut a block in Beat Saber.
- The microphone is not sent to the PC.
- The colours go magenta and green while an overlay of the headset's own SteamVR is shown. The PC's own menu is not affected.

**Battery and heat**

- The headset charges at 0.5 A at most, so the battery can drain with the cable in. Charge it in Android.
- Demanding games use about 1 % battery a minute and make the headset hot.
- Sleep is not a power-off. The battery lasts hours, not days.

**Controllers and tracking**

- With Steam Link, the headset's own menu and SteamVR point in slightly different directions from the same controller.
- Position can be lost in very fast play, close to the headset, or with a controller held low.
- New controllers can't be paired in Linux. Pair them in Android.
- The floor is assumed to be 1.60 m below your eyes when you put the headset on. If it is wrong, use
  [Set floor](../user-guide.md#the-floor).

**Everything else**

- **In beta0.6, there is now and then no Wi-Fi** (about 1 of 60 starts of Linux). Return to Android and start Linux again, or
  update to beta0.6.1.
- SteamVR on the headset makes only 36 to 40 new frames per second in its test scene.
- A sound output chosen in the menu applies only once the lobby starts again. For Bluetooth headphones, choose it in the app
  before you start Linux.
- Automatic sleep closes SteamVR, Steam Link and applications after 5 minutes without saving. The power key closes them at once.
- H.264 video shows errors in the picture. Use HEVC, the default.
- IPv4 only. WPA3, open and enterprise Wi-Fi networks do not work.
- If Android does not show up on USB after the return, unplug the cable and plug it in again.

## FAQ

**Does this replace Quest OS?**
No. Linux runs from memory, and a restart brings Android back. Without the optional storage, Linux writes nothing to the
headset's storage.

**Can it break my headset?**
It is experimental software on hardware without official support, so there is a risk. The [safety page](../safety.md) lists what
can go wrong.

**Do I need root?**
Yes, for the Android start you launch from. This project does not provide a way to get it.

**Which headsets work?**
Only the Quest 2. A Quest Pro port looks possible, and help is welcome. There is no loader for the Quest 3 and 3S, and no plan for
the Quest 1.

**Which Quest OS versions work?**
v76 to v2.10 should. Few have been tested ([which](#supported-quest-os-and-requirements)).

**Can I play my Quest games in Linux?**
No. Linux does not run Quest applications. Games are streamed from a PC.

**WiVRn or Steam Link?**
WiVRn is encrypted, reconnects by itself and has been used the longest, but its server needs Linux on the PC. Steam Link works with
SteamVR and is new in this release. It has been tested with SteamVR on Linux; Windows has not been tried.

**Why do I have to download 4 GB from Valve for Steam Link?**
Steam Link needs Valve's own files, and we may not hand them out. You can delete the download after the import.

**How long does the battery last?**
In our last test, Beat Saber, SUPERHOT VR and Half-Life: Alyx over Steam Link used 30 % in 28 minutes.

**How do I get back to Android?**
Choose "Return to Android" in the menu, or hold the power key for 3 to 6 seconds. Do not hold it longer.

**Will I lose my settings when I update from 0.5?**
No, if you install over it. Update the WiVRn server on the PC at the same time.

**Does it have hand tracking or passthrough?**
Not in this release. Both are on the [roadmap](roadmap.md).

**Is this made by Meta or Valve?**
No. The project is not affiliated with either.

## What was tested

One headset, on Quest OS `UP1A.231005.007.A1` (`52056330088900150`).

| | Result |
|---|---|
| Setting up from scratch, SteamVR import included | works |
| Steam Link, worn: Beat Saber, SUPERHOT VR, Half-Life: Alyx | works: picture, aim, throwing and vibration |
| Steam Link, not worn, 3 minutes at 120 Hz | no stalls |
| WiVRn v26.11 | Beat Saber, worn, with this project's server; a stock server on a table |
| An OpenXR application on the headset at 120 Hz | 117 to 120 new pictures per second |
| Bluetooth headphones and one gamepad | pair from the menu; the headphones play the PC's sound |
| Sleep and wake, by key and by taking the headset off | works |
| Return to Android | works; Android is back after about a minute |
| Programs list | works: shows Steam Link and SteamVR |
| beta0.6.1: the decoder and Wi-Fi faults, forced once each at a start | both recover |
| beta0.6.1, worn for 21 minutes: Beat Saber over Steam Link, the menu's Floor page and Recentre in the game | works; very fast songs still lose the hands at times |

**Built, but never run on a headset:** the boundary, Bluetooth keyboards and mice, installing applications, the view of the
room, suspending the system, hand tracking and games on the headset. The clock limits for a hot chip have not been reached.

## Measured

- Steam Link, worn for most of 28 minutes in three games: the battery went from 66 to 36 % and reached 53 C. The hottest part of the
  chip reached about 85 C.
- Steam Link, not worn: 1.6 to 1.8 % of the frames were not shown. In a simulated turn, the picture trails the head by 1 to 10 ms.
- WiVRn in beta0.5, worn for 56 minutes: the chip reached 73.6 C and the battery 46 C, and the battery went from 95 to 64 %.
- Asleep: about 270 mA from the battery (1.1 W).

## Supported Quest OS and requirements

- Tested: Quest OS on Android 14, build `UP1A.231005.007.A1` (`52056330088900150`), kernel
  `4.19.325-cip124-st8-gca1c761b6064`, with Magisk v30.7.
- On users' headsets: v2.10 (`52371960030000150`) works with Steam Link, picture and sound; Linux has started on v2.7. The
  0.6.1 app still warns on both.
- Quest OS v76 to v2.10 should work. The loader checks the kernel before it changes anything, and the app warns on every
  build but the first. v74 and older are unsupported.
- Working root (`su`), developer mode, USB debugging, and `adb` on the PC.
- A Wi-Fi network with a WPA2 passphrase, and controllers paired in Android.
- A PC with a WiVRn v26.11 server, best [this project's](../building.md#5-the-pc-server), or with SteamVR for Steam Link.
- At launch, a battery of at least 40 % and at most 42 C.

## Install and upgrade

`apk/install.sh open-quest-vr.apk` installs the app, also over beta0.5; the settings stay. **Update the PC's WiVRn server
together with it**: a v26.9 server refuses this release's client.

The APK is on the [GitHub release](https://github.com/Mac898/OQVR/releases/tag/v0.6.1) page. Its signing certificate's
sha256 is `84ec458169aadca424399243358f8142628ee662db3f658fd580acf1a727b7a4`.

## Reporting problems

Report problems on the FreeXR Discord with the app's report ("Download report") and the Quest OS build string. On a
build other than the tested one, they show whether it works.
