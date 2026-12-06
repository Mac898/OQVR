# User guide

For someone with a Quest 2 who wants to stream PC VR to it through Linux. The [release notes](release-notes-beta0.5.md)
stay the reference for the release: the signing certificate, what was tested, the measurements and the known limits.
Read [safety.md](safety.md) first.

## What you need

- A Quest 2 with Magisk root already installed. This project does not cover how to get root.
- Developer mode and USB debugging on the headset, and `adb` on the PC.
- A Quest OS build in the supported range: v76 through v2.10. Only one build is tested; the others in the range are
  unverified, and the app warns before it launches. v74 and older are unsupported. The tested build is listed under
  [Install](release-notes-beta0.5.md#install).
- A WPA2-personal Wi-Fi network. WPA3, open and enterprise networks do not work.
- Controllers paired in Android beforehand. Linux has no Bluetooth.
- A PC with a WiVRn server built with this project's patches ([building.md](building.md#the-pc-server)).
- Battery at least 40 % and at most 42 C: the launch refuses otherwise.

## Install the app

`apk/install.sh open-quest-vr.apk` installs it and checks that the headset has exactly that file
([apk/README.md](../apk/README.md#installing)). The release APK's signing certificate is in the release notes.

Open the app from "Unknown sources" in the headset's library. It is called open-quest-vr. Grant root in Magisk's
prompt. The app has no network permission.

## The app's settings

The app has five tabs over a live status area. Without root, a "Root needed" panel with an "Ask Magisk for root"
button covers every tab except Reports.

### Launch

- **Launch** asks for a confirmation, then starts Linux.
- **Ask Magisk for root** asks again.
- **Remove staged files** deletes the launch's files in `/data/local/tmp`. The app does this by itself after a launch.
- **Turn Android Wi-Fi off before the launch** and **back on after the return**: both on by default. Linux uses its own
  Wi-Fi connection during the session.

The status area also shows the Quest OS version check: tested, unverified, unsupported or not known yet.

### Linux

- **Start the lobby after Linux boots**: on by default.
- **Controllers in the lobby**: on by default. They give orientation and buttons, to point at a server and type the
  PIN.
- **6DoF tracking in the lobby**: on by default. It needs this headset's calibration (the firmware option below);
  without it the lobby tracks orientation only.
- **Sound**: Speaker (default, at a low level), Headphones or Off.
- **Microphone**: on by default. It is offered to the PC while the PC uses a microphone.
- **Controller vibration**: on by default. The streamed application's vibration reaches the controllers.
- **Proximity sleep**: on by default. The picture goes black while the headset is off your face.
- **Give Linux this headset's own firmware and calibration**: on by default. The app copies them from Android into its
  own storage at each launch; Linux needs them for the GPU, Wi-Fi, video and audio. Nothing is sent anywhere.
- **USB debug shell on Linux**: off by default. On, it gives a root shell with no password on the USB cable's network
  link (`10.42.0.2`). Turn it on only for development.
- **Root password**: Linux's root accounts are locked, so the password set here is the one SSH accepts. Leave the field
  empty for 12 random digits, shown once in a dialog with a Copy button. The app keeps only a hash. The launch
  refuses to start without one. A typed password has 8 to 64 printable ASCII characters.
- **Optics file**: "Load optics file" takes your own calibration file; "Use the headset's own" drops it. By default
  Linux makes it from this headset's display calibration at each launch.

### Network

- **Wi-Fi network for Linux**: a network name and a WPA2 passphrase, typed, or picked from the networks Android has
  saved. The app keeps only the derived key.
- **SSH key**: "Load public key" takes an `ssh-ed25519` public key file. Without a key Linux starts no SSH server,
  and the front LED stays green instead of turning white. "Remove SSH keys" drops the keys and the headset's host key.
- **Extra subnets**: up to four private subnets that may also reach SSH, for a PC on another subnet of the same network.

### Streaming

The pairing key. The app makes it once and gives it to Linux at every launch, so a PC that paired once knows the
headset afterwards. **Forget pairing** makes a new key; the PC asks for a PIN again.

### Reports

"Make a report", "Download report" (copies the newest to `/sdcard/Android/data/org.openquestvr.userspace/files/`),
"Delete reports", and the firmware and calibration scan. Two options: make a report after the return (on) and do the
clean-up and report when Android starts (on). Reports have addresses, network names and secrets removed
([apk/README.md](../apk/README.md#the-report)).

## Launching

Press Launch and confirm. The front LED goes through red, green and white
([led-diag-code.md](led-diag-code.md), [release notes](release-notes-beta0.5.md#what-success-looks-like)); the lobby
appears on the display once the LED has left red. A launch that fails at the jump restarts the headset into Android.

## The lobby and pairing

The lobby lists WiVRn servers it finds over mDNS. Point at one with a controller.

1. On the PC, run `wivrnctl pair`. It prints a six-digit PIN and opens pairing for 2 minutes.
2. In the lobby, pick the server and type the PIN on the keypad.

Later boots connect without a PIN.

**PC and headset on different subnets.** mDNS discovery works on one subnet only. Add the PC in the lobby by its IPv4
address (port 9757), and allow the headset's subnet in the PC's firewall.

## Streaming

Open these on the PC's firewall:

- 9757 TCP and UDP, the stream;
- UDP 5353, mDNS discovery.

The headset has IPv4 only. HEVC is the default and decodes cleanly; H.264 shows picture artefacts.

**Steam and BSManager games.** A game finds the WiVRn server through the OpenXR runtime file. Set the game's launch
option to `XR_RUNTIME_JSON=/path/to/openxr_wivrn.json %command%`, where the path is the `openxr_wivrn.json` of your
server build: `<install prefix>/share/openxr/1/openxr_wivrn.json`.

## Sleep and wake

A short press of the power key puts the headset to sleep: the client stops and the display goes dark. A second short
press wakes it. The server keeps its session. The lobby forgets a server you added by address after sleep; add it
again.

## Return to Android

Hold the power key for 3 to 6 s. The LED blinks green fast from 3 s and the display blinks once: release. Android
starts again, and the app cleans up and writes a report. Never hold longer: at about 12 s the headset does a cold reset,
and the report says "no log from the last session (cold reset)".

## Battery and heat

- Charging with Linux running is capped at 0.5 A, which can be less than the headset draws. The battery can drain
  with the cable in. Charging stops above 52 C and resumes at 50 C.
- At 53 C battery temperature the init logs a warning. At 58 C it stops the stream or lobby.
- The headset restarts into Android on its own when the battery is below 25 % or above 59 C on three reads in a row,
  and when a hot zone stays hot after the stream stopped. The full rules are in
  [initramfs.md](initramfs.md#the-monitor).
- Streaming with head tracking on is the hottest case. The release notes list the measured temperatures.

## Troubleshooting and recovery

The [recovery table](release-notes-beta0.5.md#recovery) is the reference: back to Android, held too long, red blinking,
Android not coming back, heat, low battery. In short:

- A dark display after a return or reset: a hold of about 12 s resets the headset, and Android starts again.
- The LED stays green: no SSH key was loaded. The lobby does not need it.
- The lobby does not list the server: the firewall ports above are closed, or PC and headset are on different subnets.
  Add the server by address.
- A launch that refuses names its reason in the status area: battery, temperature, Android still starting, no root,
  no root password.
- "Download report" copies the newest report for a problem report. Give the Quest OS build string with it.

Uninstall: [release notes](release-notes-beta0.5.md#uninstall).
