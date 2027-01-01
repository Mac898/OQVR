# User guide

Read [safety.md](safety.md) first. The [release notes](release/beta0.7.md) list what the release contains, what was tested
and the known limits.

## What you need

- A Quest 2 with working root (`su`) for the Android boot you launch from. This project does not provide or recommend a
  way to get root.
- Developer mode and USB debugging, as Meta's developer documentation describes, and `adb` on the PC.
- Quest OS v76 to v2.10. Few are tested ([which](release/beta0.7.md#supported-quest-os-and-requirements));
  the app warns on the others. v74 and older are unsupported.
- A Wi-Fi network: WPA2, WPA3, open or enterprise (PEAP or TTLS).
- Touch controllers paired in Android. Linux cannot pair new ones.
- A PC with a WiVRn v26.11 server. A stock one works (tried on a table, not worn); one with this project's patches
  [is better](building.md#5-the-pc-server). Version 26.9 and older refuse the headset.

## Install the app

1. Run `apk/install.sh open-quest-vr.apk`. It installs the app and checks the installed file. Add `--replace` if an app
   signed with another key is installed. The release's signing certificate is in the
   [release notes](release/beta0.7.md#install-and-upgrade); `apksigner` checks it.
2. In the headset's library, open "Unknown sources" and start OQVR.
3. Allow it in your root tool's prompt.

The app has no network permission.

## The app's settings

The settings survive removing and reinstalling the app. The pages are listed on the left. The last message stands at the
bottom; **Show log** shows them all. Without root, a "Root needed" panel covers every page except Reports.

For a first setup, go through Launch's list from top to bottom.

### Launch

The list shows what is ready and what is missing: root, the headset, storage, SteamVR, Wi-Fi and the PC address. Press a
line to go to its settings. SteamVR and the PC address are optional; Linux also starts without Wi-Fi. Pressing
**Headset** shows PASS, WARNING or FAIL for everything a launch needs; a FAIL says what to do. **Launch** offers to create
the storage if there is none yet, else it asks for a confirmation and starts Linux.

### Storage

- **Storage for Linux**: [the read-write volume](#the-read-write-volume).
- **SteamVR**: [its own steps](#get-steamvr). "Use SteamVR" turns on by itself after an import.
- **Delete storage** removes everything the app keeps outside its own data: Linux's storage, SteamVR and the settings. It
  names each item first.

### Network

- **Wi-Fi for Linux**: one of the networks Android has saved, WPA2 only. You can join any other from the menu in Linux.
  A network with addresses in 10.42.0.x is left again, since the USB cable uses them: change the range on the router.
  SSH answers other devices on whatever network you join, public ones included.
- **Country**: two letters, for the local Wi-Fi rules. It decides which channels and how much power Linux's Wi-Fi may use.
  Empty takes Android's.
- **Android's Wi-Fi**: off before the launch and on again after the return. Both are on.
- **SSH**: loads an `ssh-ed25519` public key file. Without a key there is no SSH server. The log shows the line for the PC's
  `known_hosts`.

### Streaming

| Setting | Default | Meaning |
|---|---|---|
| PC address | none | address or name, with an optional port (9757). Needed for Steam Link (an IPv4 address) and for a PC on another subnet. The system menu can set it too; the last change counts |
| Connect automatically | on | connects at the start, after a wake and when a stream ends |
| Forget pairing | | makes a new pairing key; the PC asks for a PIN again |
| Rendered size | 100 % | 120 % and 140 % flicker less in the centre, but the PC renders 1.4 or 2 times the pixels |
| Low-delay sound | off | about 20 ms sooner; not for Bluetooth |
| Lower the bitrate when decoding falls behind | off | useful only above the default 130 Mbit/s. With an AMD or Intel graphics card it needs the patched server |
| Wi-Fi power saving | off while streaming | on, data from the PC can wait up to 0.3 seconds |

### Linux

| Setting | Default | Meaning |
|---|---|---|
| Start the lobby after boot | on | |
| Controllers in the lobby | on | to point at a server and type the PIN |
| Position tracking (6DoF) | on | head and controller positions, not only their direction. Needs the firmware and calibration (Advanced) |
| Sound | Speaker | Speaker, Headphones, Bluetooth or Off. Bluetooth plays on the speaker while no headphones are connected |
| Microphone | on | the PC gets it only while it uses a microphone |
| Controller vibration | on | |
| Bluetooth | as last time | off until you turn it on once ([below](#bluetooth)). Kept on the storage |
| Screen off | on | the picture goes black while the headset is off your face |
| Sleep after 30 s | on | [below](#sleep-and-wake). Needs the option above |
| Root password | random | needed for a launch; SSH accepts it. Leave the field empty to get 12 random digits, shown once. The app keeps only a hash |

### Reports

A report collects the logs of the last session, without network addresses, names and secrets. By default the app makes one
after each return. **Download report** copies the newest to `/sdcard/Android/data/org.openquestvr.userspace/files/`, from
where `adb pull` gets it. Send it with a problem report, together with the Quest OS build.

The system menu's System page makes a report of the running session. With the read-write volume it is kept there, where
the app does not reach it; fetch it over SSH.

### Advanced

A normal setup needs nothing here.

| Setting | Default | Meaning |
|---|---|---|
| Remove staged files | | deletes a launch's leftovers, which the app also does by itself |
| Give Linux this headset's own files | on | the firmware and calibration Linux needs for the GPU, Wi-Fi, video, sound and tracking. They stay on the headset. **Check the files** lists what is there |
| Lens settings | made at launch | from the headset's own display calibration, or load your own file |
| Extra SSH subnets | none | up to four private subnets that may also reach SSH |
| Your own add-on image | | for development ([how](../apk/README.md)) |
| USB debug shell | off | **a root shell without a password** on the USB cable. For development only |

## The read-write volume

The volume is the one place where Linux may write: a 10 GiB file in Android's storage that the app makes and owns. Linux
does not start without it. It keeps the VR programs, Bluetooth pairings, some settings, games and logs across sessions.
An existing volume of another size stays in use. **Keep nothing on it that you cannot lose.**

**Back up first.** Linux writes to this file on Android's storage itself. A fault could damage Android's data and at worst
need a factory reset. The volume can be used on every Quest OS version this release supports. It has been tested on one, with
kernel `4.19.325-cip124-st8` ([what was tested](hardware/storage.md#what-was-tested)); for the others, the storage code of
their kernels was compared with that one's.

Create, check and delete it on the Storage page. Creating needs 25 % battery and leaves at least 4 GiB, and a tenth of
Android's storage, free; if it does not fit, the app says how much is needed.

After a crash Linux repairs the volume by itself. If it cannot, or a check fails, it returns to Android, and the app says
why. "Try again" on the Storage page allows another launch; Delete and Create make an empty volume.

## Get SteamVR

Steam Link and SteamVR need Valve's own files, which this project may not include. You download Valve's Steam Frame image,
about 4 GB, and the app imports SteamVR from it.

1. Get the image onto the headset, in one of two ways. Read the licence on Valve's page first.
   - **On the headset:** on the Storage page, press **Valve's download page** and download the image.
   - **From a PC:** download it from [Valve's page](https://store.steampowered.com/steamos/download/?ver=steamframe), do not
     unpack it, and copy it over the USB cable while the headset runs Android:

     ```sh
     adb push steamframe-*.img.bz2 /sdcard/Download/
     ```

2. In the app, press **Import the download** and pick the file, usually in Downloads. Leave the app open: it takes
   several minutes. **Cancel** changes nothing.
3. The app then offers to delete the download. Linux gets SteamVR at the next launch.

The import needs 1 GB of free storage beside the download, and SteamVR then takes about 200 MB. If the app says the file is
damaged or not complete, download it again. If it expected something else, Valve's image has changed; the SteamVR already
installed stays.

## Launching

Press Launch and confirm. **The launch refuses** with a reason and the measured value when something does not fit: battery
below 40 % or above 42 C (or below 10 % or 3.5 V on the pack's own gauge), no root password, Android still starting, no
root, a headset that is not a Quest 2, or no loader for the Quest OS build. If the jump fails, the headset restarts into
Android. If it says that Android's secure memory is in the way, press Launch again; if that does not help, restart the
headset.

The display lists the steps of the start, and a failed one in red with its reason. The first start of a new release also
installs the VR programs' [packages](packages.md), and the display counts them.

The front LED shows the progress. The lobby appears once it has left red.

| LED | Meaning |
|---|---|
| blue, pulsing | the kernel is alive |
| red | the first programs run; USB is not up yet |
| green | USB is up; pulsing once a PC is connected |
| white | Linux is up with its SSH server. Without an SSH key it stays green |
| red, blinking fast | a reset follows within about 30 s |
| red, blinking slowly | a reset is wanted, but there is no watchdog |
| white and coloured flashes in a pattern | USB did not come up: a [diagnostic code](led-diag-code.md) |

## The lobby and pairing

The lobby lists the WiVRn servers in the same subnet and the PC from the app's settings. Point at one with a controller to
connect.

1. On the PC, run `wivrnctl pair`. It prints a six-digit PIN, valid for 2 minutes.
2. In the lobby, pick the server and type the PIN.

Later sessions need no PIN. Pairing shows the headset to the PC, not the PC to the headset: a paired headset accepts any
machine that answers at the PC's address, so stream only on a network you trust. `wivrnctl unpair` removes a headset from
the PC. `wivrn-server --no-encrypt` needs no PIN at all; use it only on a network you trust.

For a PC on another subnet, enter its address in the app and allow the headset's subnet in the PC's firewall.

### The floor

Each time you put the headset on, the floor is placed 1.60 m below your eyes. To set the real one, press **Set floor** in the
[system menu](#the-system-menu), in any application. Touch the floor with a controller where the
headset can see it, and pull its trigger. Then keep the headset on for at least 15 seconds, in your usual position: it
learns your eye height. If you stand for part of the time and sit for the rest, it keeps the standing height. The lobby's
Tracking page has the same buttons.

After a sleep, or when you change between the lobby, Steam Link and other programs, the headset can't see how far it is
from the floor. It then takes the eye height it learned. If you were bent or seated at that moment, the floor is wrong: take
the headset off, and put it on again in your usual position.

**1 cm down** and **1 cm up** on the menu's Play area page move the floor from where it is; the page shows your eyes'
height above it. A floor more than 2.3 m below your eyes is not accepted. **Reset floor** on the menu's Play area page goes
back to 1.60 m: press it standing up.

## Streaming

Open port 9757 (TCP and UDP) and UDP 5353 in the PC's firewall. The headset has IPv4 only.

Use HEVC, the default. H.264 shows picture artefacts; you get it if the server's `config.json` asks for it or the PC's
encoder has no HEVC.

For Steam and BSManager games, set the launch option `XR_RUNTIME_JSON=/path/to/openxr_wivrn.json %command%` with the path
`<install prefix>/share/openxr/1/openxr_wivrn.json` of your server build.

When the PC stops answering, the lobby says so after a second, and the stream goes on when the PC is back. After 30 seconds
the lobby gives it up. With "Connect automatically" on, it then tries the PC every 5 seconds.

## Steam Link

With [SteamVR imported](#get-steamvr), the system menu has **Steam Link**. It streams from SteamVR on your PC, until
**End, lobby** ends it. When a stream ends, the lobby comes back and says why; after a stop for heat, or a sleep,
press the power key for it. **Experimental.**

On the PC, once:

1. Install SteamVR and close it. In `steamvr.vrsettings`, in Steam's `config` directory, add
   `"driver_vrlink": { "reqEncMode": "open", "10bit": false }`. **The stream is then not encrypted, and any device on the
   network can connect to SteamVR**: use it at home only, and remove the line when you no longer use Steam Link.
2. Let UDP port 10400 in through the firewall, from your own network.
3. For 120 Hz, set 120 in SteamVR's video settings.

[More on these settings](../userspace/steamlink/README.md#steam-link).

For each stream, start SteamVR on the PC first, then press **Steam Link**. Without a PC set, the menu asks for its IPv4
address, which the PC's network settings show. **Change PC** on the Streaming page changes it, during a stream too. The page
lists PCs that announce themselves, which only those with a WiVRn server do. The address stays for the next start, and the
app shows it after the return to Android.

While no video comes, the menu opens and shows the address and what to check on the PC. It closes when the picture is
there. The address page and this one have not run on a headset.

- When the PC goes silent for 15 s, the headset connects again by itself. SteamVR on the PC sometimes stops sending in
  mid-stream; restart it there if the picture does not come back. This reconnecting has not run on a headset yet.
- The PC sees Quest 2 Touch controllers. The left menu button opens the PC's dashboard; the right Meta button opens the
  headset's own [menu](#the-system-menu).
- While an overlay of the headset's own SteamVR is shown, the stream's colours are wrong (magenta and green). The PC's own
  menu is not affected.

## Programs

**Programs** in the system menu lists the installed applications. One with windows opens beside the lobby. A VR application
takes the lobby's place; when it ends, or you press **End, lobby**, the lobby comes back. Steam Link and SteamVR are in the
list once SteamVR is imported. SteamVR starts with an empty home. In a build with the [games
image](../userspace/games/README.md#steams-own-games), so are the games its Steam has installed. A program that can't
start now says why. The button is grey while WayVR is off. You can [add your own](packages.md) from a root shell; only a
small test package has been tried.

## Files from the PC

Plug the headset into the PC and turn on **Connect to PC** in the system menu (System). The PC's file manager then shows
**OQVR** with your shared folder: copy apps, pictures and other files in and out. This needs the read-write volume. Linux and Windows
need nothing for it, a Mac needs a program for MTP. It has not run on a headset yet, nor with Windows.

Turn it off, or pull the cable. An app you copied in is installed [by a command](packages.md#an-app-from-the-pc), not by the copy.
[What to know about copies](../userspace/oqvr-files/README.md#what-to-know-about-copies)

## The system menu

A short press of the right Meta button opens the menu over any application and pauses it; holding the button recentres
the view. It has been used worn over the lobby, and in a Steam Link game before it had tabs.

The tabs on the left stay in view. The menu always opens on Home. B goes back, and closes the menu from Home. An entry that
cannot be used now is grey and says why.

| Tab | Holds |
|---|---|
| Home | battery, the controllers' batteries, time, warnings, volume, Steam Link, Programs, Recentre, Set floor, Sleep, Close |
| Streaming | Steam Link and its [PC](#steam-link) |
| Sound | volume, output, microphone |
| Wi-Fi | the network in use and those nearby: join one, forget a saved one. Networks are kept on the read-write volume; without it they are gone after the return to Android. One brought from Android comes back at the next start until you forget it in the app too. An enterprise network asks for your user name, your password and the name in its server's certificate: ask who runs the network for that name |
| Bluetooth | [devices](#bluetooth) |
| Play area | the [floor](#the-floor) and the boundary |
| Display | the lens position; the rate of applications: 72, 90 or 120 Hz |
| Updates | [updates of the programs, and whether a newer system is out](#updates); the tab has a mark if so |
| System | version, time, temperatures, address, storage, a report, [Connect to PC](#files-from-the-pc), Return to Android |

The volume is a slider: point at it and hold the trigger, or push the thumbstick left and right on it. **-** and **+** move it one
step of 0.75 dB; Bluetooth headphones have steps of 3 dB. The speaker starts at -15 dB. A level you set is remembered, one
for the speaker and one for wired headphones.

The headset's volume buttons change the same level by 3 dB a press, and go on while one is held. They do nothing while the
headset sleeps or is locked. Not tried on a headset yet.

The controllers report their batteries in steps of 10 %. At 20 % a notice comes once. That fits alkaline cells; rechargeable
ones have a lower voltage and may read low while they still have charge.

A new rate counts from the next start of the lobby or Steam Link. The display itself stays at 120 Hz, so 120 moves the
smoothest. The time shows once the headset has it from the internet; it is in the time zone Android had when you started Linux.

**The boundary** is a circle of 1 m around the centre of the play space. A wall appears when your head or a controller
comes within 0.5 m of it. **Do not rely on it for your safety**: it knows nothing of the room, draws nothing before the
first tracked position, and can appear when tracking jumps. While the headset cannot tell where you are, a wall that is
there stays, but no new one appears, wherever you walk. It has been tried once: the wall was seen in time.

## Bluetooth

For headphones, gamepads, keyboards and mice. **Experimental**: headphones have been paired this way and
played sound, and one gamepad (a DualSense) was paired and vibrated. It has not been tried in an application. Keyboards and mice
have not run on a headset.

1. In the app, before you start Linux, set Bluetooth to On on the Linux page. For headphones, also set Sound to "Bluetooth".
2. Put the device in pairing mode, then press Scan and Pair on that page. A keyboard shows a code in the menu; type it on the
   keyboard. A device that wants a PIN entered on the headset cannot be paired.

Sound can also be changed in the system menu, but the change applies only when the lobby starts again, for example after Steam
Link. If a device does not pair, choose Forget for it in the menu and pair it again.

Gamepads work in OpenXR applications and games on the headset. During a WiVRn stream, gamepads, keyboards and mice go to the
PC ([what the PC needs](../userspace/wivrn/README.md#keyboards-mice-and-gamepads)). For Steam Link, pair the gamepad with the
PC. Linux keeps its pairings apart from Android's.

## Sleep and wake

A short press of the power key puts the headset to sleep: the stream stops and the display goes dark. The next press wakes
it and the headset rejoins the PC. A stock WiVRn server ends a session in which no application runs, and the headset then
starts a new one.

With "Sleep after 30 s" on, the headset also falls asleep after 30 s off your face and wakes when you put it on.
Something lying close to the sensor between the lenses counts as a face.

A game from the games launcher is paused meanwhile and goes on when you put the headset on. SteamVR, Steam Link and installed
applications cannot be paused and run on in the dark. After 5 minutes off your face **all of them are closed without
saving**, unless Steam is downloading. The power key's sleep closes them at once. Press the key before you pack the
headset: then only the key wakes it.

## Updates

Opening the menu's **Updates** page checks for updates, and nothing else does. The project's update server and github.com
then see your IP address ([details](../userspace/oqvr-update/README.md)). If it says that the clock is not set, try again a
minute later.

**Programs** (the lobby, Monado, WiVRn, Steam Link, WayVR) update in the headset: **Update all**, or one of the list, which
shows what is new first. Nothing is downloaded before you press Update, and nothing installed before every file is there and
checked. The lobby then starts again. If it does not come up, the headset goes back to the versions it came with.

An update needs 20 % battery and does not start during a stream, a game or a program. Updating this way has not run on a
headset yet.

**Test versions** are newer and less tried. Turn them on to see them, then update all or only one. After you turn them off,
**Back to the release** installs the release's versions again.

**The system** (Linux itself) does not update in the headset. If a newer one is out, download the new APK from the
[releases page](https://github.com/Mac898/OQVR/releases) on the PC and [install it](#install-the-app).

## Return to Android

Hold the power key for 3 to 6 s and let go when the LED blinks green fast and the display blinks once. **Return to
Android** on the menu's System page does the same. **Don't hold longer**: at about 12 s the headset resets hard and the
session's log is lost.

## Battery and heat

Linux charges slowly, at up to 0.5 A to about 4.10 V. The headset can use more than that, so **the battery can drain with
the cable in**, and always does above 4.10 V. Charge in Android.

| Reading | What happens |
|---|---|
| battery above 45 C, or below 10 C | charging pauses; it resumes at 43 C, or 12 C |
| battery at 53 C | a warning |
| a fast CPU core at 90 C, or the GPU at 95 C, over 5 s | its clock goes down, so frames may drop. At 95 C a warning is logged |
| battery at 58 C, or a part of the chip at 110 C (a board sensor at 75 C) | the stream, lobby, game or SteamVR stops, and stays off until you start it again |
| battery above 59 C, below 10 %, or below 3.5 V, three readings in a row | the headset returns to Android |
| a part of the chip at 115 C, or one that stays hot after the stream stopped | the headset returns to Android |

The lower clocks and the stops at 110 and 115 C have not been reached on a headset.
Linux does not measure how warm the outside gets. Take the headset off if it feels hot.

"The battery is not charging" in the headset means that charging is off until the next start of Linux. "Charging is
paused" gives the reason and ends by itself. Streaming with head tracking is the hottest use
([measured](release/beta0.6.md#measured)).

## Troubleshooting

| Problem | What to do |
|---|---|
| The LED stays green | nothing is wrong: no SSH key was loaded |
| The LED blinks red | wait for the reset |
| The LED flashes white and colours in a pattern | see [the blink code](led-diag-code.md) |
| The display stays dark after a return or reset | hold the power key for about 12 s, then start the headset normally. Charge it if the battery was low |
| The headset went back to Android by itself | heat or a low battery; the report names the reason |
| Linux has no Wi-Fi, but the last start did (the lobby says "Wi-Fi did not start this time") | return to Android and start Linux again |
| Steam Link says there is no video decoder (the lobby says that it did not start) | return to Android and start Linux again |
| Steam Link waits for video | see [what the PC needs](#steam-link) |
| Steam Link's picture freezes or stays poor | restart SteamVR on the PC |
| The launch says Android's secure memory is in the way | press Launch again; if it stays, restart the headset |
| The view slides away, or the controllers hang in the air | mirrors, windows, switched-off TVs and other large glossy surfaces mislead the cameras. Cover them or face away from them |
| You are too tall or too short in VR | take the headset off and put it on again in your usual position. If that does not help, [set the floor](#the-floor) again |
| The lobby does not list the PC | check the [firewall](#streaming-1), or enter the PC's address in the app or the system menu |

## Uninstall

1. Press "Remove staged files" on the Advanced page.
2. Press "Delete storage" to leave nothing behind. Otherwise the volume, the add-on image and the settings stay for the
   next install.
3. Run `adb uninstall org.openquestvr.userspace`.

Remove the app from your root tool's list if you want. To go back to an older release, uninstall and install the older one;
releases that do not know the kept settings start with their defaults.
