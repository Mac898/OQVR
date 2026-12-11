# User guide

Read [safety.md](safety.md) first. The [release notes](release/beta0.5.md) list what the release contains, the
signing certificate, what was tested and the known limits.

## What you need

- A Quest 2 with Magisk root already installed. This project does not cover how to get root.
- Developer mode and USB debugging on the headset. Developer mode needs a developer organisation on a Meta account
  (created on Meta's developer site) and the toggle in the Meta phone app, under the headset's developer mode
  settings. Then connect the headset to the PC by USB and accept the "Allow USB debugging" prompt in the headset,
  with "always allow" ticked for that PC. Meta's own documentation describes both steps.
- A Quest OS build in the supported range, v76 through v2.10. Only one build is tested. The others in the range are
  unverified, and the app warns before it launches. v74 and older are unsupported. The tested build is in the
  [release notes](release/beta0.5.md#supported-quest-os-and-requirements).
- A WPA2-personal Wi-Fi network. WPA3, open and enterprise networks do not work.
- Controllers paired in Android beforehand. Linux has no Bluetooth.
- A PC with a WiVRn server built with this project's patches ([building.md](building.md#9-the-pc-server)).
- Battery at least 40 % and at most 42 C. The launch refuses otherwise.
- `adb` on the PC. To check the APK's signer, also `apksigner` (the Debian and Ubuntu package of that name).

## Install the app

`apk/install.sh open-quest-vr.apk` installs the app and checks that the headset has exactly that file
([apk/README.md](../apk/README.md#installing)). `--replace` first uninstalls an app signed with another key and deletes
its settings. The release APK's signing certificate is in the [release notes](release/beta0.5.md#install-and-upgrade).

The app, open-quest-vr, is under "Unknown sources" in the headset's library, where apps that do not come from the
store are listed. Open it and grant root in Magisk's prompt. The app has no network permission.

## The app's settings

The app has five tabs over a live status area. Without root, a "Root needed" panel with an "Ask Magisk for root"
button covers every tab except Reports. "Not now" hides it until the app's next start.

### Launch

- **Launch** asks for a confirmation, then starts Linux.
- **Ask Magisk for root** asks again.
- **Remove staged files** deletes the launch's files in `/data/local/tmp`. The app also does this by itself after a
  launch.
- **Turn Android Wi-Fi off before the launch** and **back on after the return**: both on by default. Linux makes its
  own Wi-Fi connection during the session.

The status area also shows the Quest OS version check: tested, unverified, unsupported or not known yet.

### Linux

- **Start the lobby after Linux boots**: on by default.
- **Controllers in the lobby**: on by default. They give orientation and buttons, to point at a server and type the
  PIN.
- **6DoF tracking in the lobby**: on by default. It tracks head position, and with the controllers on, controller
  position from their LEDs. It needs this headset's calibration (the firmware option below). Without it the lobby
  tracks orientation only.
- **Sound**: Speaker (default, at a low level), Headphones or Off.
- **Microphone**: on by default. It is offered to the PC while the PC uses a microphone.
- **Controller vibration**: on by default. The streamed application's vibration reaches the controllers.
- **Proximity sleep**: on by default. The picture goes black while the headset is off your face.
- **Give Linux the read-write volume**: off by default. See [The read-write volume](#the-read-write-volume).
- **Give Linux this headset's own firmware and calibration**: on by default. The app copies them from Android into its
  own storage at each launch. Linux needs them for the GPU, Wi-Fi, video and audio. Nothing is sent anywhere.
- **USB debug shell on Linux**: off by default. On, it gives a root shell with no password on the USB cable's network
  link (`10.42.0.2`). Turn it on only for development.
- **Root password**: Linux's root accounts are locked, so this is the password SSH accepts. A typed password has 8
  to 64 printable ASCII characters. An empty field gives 12 random digits, shown once in a dialog with a Copy button.
  Screenshots and casting do not capture the dialog, and Copy clears the clipboard after 60 s. The app keeps only a
  hash. The launch refuses to start without a password.
- **Optics file**: by default Linux makes it from this headset's display calibration at each launch. "Load optics
  file" takes your own calibration file instead, and "Use the headset's own" drops it.

The Linux tab also has the read-write volume's own section.

### Network

- **Wi-Fi network for Linux**: a network name and a WPA2 passphrase, typed, or picked from the networks Android has
  saved. The app keeps only the derived key. Networks that require PMF join too. Android keeps some saved passphrases
  encrypted where the app cannot read them: type those. With no network set, Linux powers no radio.
- **SSH key**: "Load public key" takes an `ssh-ed25519` public key file. Without a key Linux starts no SSH server,
  and the front LED stays green instead of turning white. "Remove SSH keys" drops the keys and the headset's host
  key. The status area shows the host key's fingerprint and the line for the PC's `known_hosts`.
- **Extra subnets**: up to four private subnets that may also reach SSH, for a PC on another subnet of the same network.
  They only widen who may connect: a login still needs the key or the root password.

### Streaming

- **PC address**: the PC's IPv4 address or host name, with an optional port (default 9757). The lobby lists this PC
  from its first start, also when the PC is on another subnet.
- **Connect automatically**: on by default. The lobby connects to the PC address by itself at its start, after a wake
  from sleep and when a stream ends.

- **Forget pairing**: the app makes a pairing key once and gives it to Linux at every launch, so a PC that paired
  once knows the headset afterwards. This button makes a new key, and the PC asks for a PIN again.

### Reports

"Make a report", "Download report" (copies the newest to `/sdcard/Android/data/org.openquestvr.userspace/files/`),
"Delete reports", and the firmware and calibration scan. Two options, both on by default: make a report after the
return, and do the clean-up and report when Android starts. Reports have IP addresses (IPv4 and IPv6, except the USB
link's), network names and secrets removed ([apk/README.md](../apk/README.md#the-report)).

## The read-write volume

The volume is the one place Linux may write: a file of fixed size in Android's storage that the app makes and owns.
The Linux tab's "Read-write volume" section creates it (1 to 32 GiB, default 12), checks it and deletes it. A create
asks for a confirmation, is refused below 25 % battery, and is refused when Android's storage would keep less than the
larger of 4 GiB and a tenth of its size free. With "Give Linux the read-write volume" on, the launch checks the volume
and hands it to the kernel, and the app checks it again after the return. A failed check leaves only the volume out of
the launch. The kernel side is in [hardware/storage.md](hardware/storage.md#the-read-write-volume), the Linux tool
in [rootfs.md](rootfs.md). This path is untested on a headset.

## Launching

Press Launch and confirm. The front LED goes through red, green and white ([led-diag-code.md](led-diag-code.md),
[initramfs.md](initramfs.md)). The lobby appears on the display once the LED has left red. A launch that fails at the
jump restarts the headset into Android.

| LED | Meaning |
|---|---|
| blue heartbeat | the kernel is alive |
| red solid | the init is running and waits for the USB controller |
| green solid | the USB gadget is bound; green heartbeat once a PC has configured it |
| white solid | Linux is up: the SSH server runs, and the USB shell too if you turned it on |

White needs an SSH server, so without a loaded SSH key the LED stays green. The lobby does not depend on it.

## The lobby and pairing

The lobby lists the WiVRn servers it finds over mDNS, and the PC given in the app's PC address setting. With
"Connect automatically" on, it connects to that PC by itself. Otherwise point at a server with a controller. The
lobby keeps its list across client restarts.

1. On the PC, run `wivrnctl pair`. It prints a six-digit PIN and opens pairing for 2 minutes.
2. In the lobby, pick the server and type the PIN on the keypad.

Later boots connect without a PIN. `-d MINUTES` on `wivrnctl pair` keeps pairing open longer. After pairing, the
server's log shows the connection and `wivrnctl list-paired` lists the headset. "Forget pairing" in the app makes a
new key, and `wivrnctl unpair` drops the old entry. The key is never shown or logged, and the app's report redacts
it. On a network you trust, `wivrn-server --no-encrypt` needs no PIN.

mDNS discovery works on one subnet only. For a PC on another subnet, allow the headset's subnet in the PC's firewall
and do one of these:

- enter the PC in the app's PC address setting
- add it in the lobby by its IPv4 address (port 9757)
- connect from a shell on the headset with `/tmp/oqvr/wv/bin/oqvr-wv-run connect HOST`
  ([userspace/wivrn/README.md](../userspace/wivrn/README.md)).

## Streaming

Open these on the PC's firewall:

- 9757 TCP and UDP, the stream
- UDP 5353, mDNS discovery

The headset has IPv4 only. HEVC is the default and decodes cleanly. H.264 shows picture artefacts. A server without
a codec in its `config.json` takes HEVC on hardware that encodes it. A config that sets `h264`, or an encoder without
HEVC (such as `x264`), gives H.264. For a client started from a shell, `OQVR_WV_CODEC=h264` for
[userspace/wivrn/oqvr-wv-run](../userspace/wivrn/oqvr-wv-run) asks for H.264.

**Steam and BSManager games.** A game finds the WiVRn server through the OpenXR runtime file. Set the game's launch
option to `XR_RUNTIME_JSON=/path/to/openxr_wivrn.json %command%`, where the path is the `openxr_wivrn.json` of your
server build: `<install prefix>/share/openxr/1/openxr_wivrn.json`.

## Sleep and wake

A short press of the power key puts the headset to sleep: the client stops and the display goes dark. A second short
press wakes it. The server keeps its session through the sleep and the headset rejoins it. With "Connect
automatically" on, the lobby connects to the PC again by itself.

## Return to Android

Hold the power key for 3 to 6 s. From 3 s the LED blinks green fast and the display blinks once: release then.
Android starts again, and the app cleans up and writes a report. Never hold longer. At about 12 s the headset does a
cold reset, and the report says "no log from the last session (cold reset)".

## Battery and heat

- Charging with Linux running is capped at 0.5 A, which can be less than the headset draws. The battery can drain
  with the cable in. Charging stops above 52 C and resumes at 50 C.
- At 53 C battery temperature the init logs a warning. At 58 C it stops the stream or lobby.
- A CPU, GPU or on-die zone at 90 C (a board sensor at 75 C) stops the client. The 85 C level is only logged.
- The headset restarts into Android on its own when the battery is below 25 % or above 59 C on three reads in a row,
  and when a hot zone stays hot after the stream stopped. The full rules are in
  [initramfs.md](initramfs.md#the-monitor).
- Streaming with head tracking on is the hottest case. The release notes give
  [measured temperatures](release/beta0.5.md#measured).

## Troubleshooting and recovery

| Situation | What it looks like | What to do |
|---|---|---|
| Back to Android | Linux is running | Hold the power key for 3 to 6 s ([Return to Android](#return-to-android)). A short press is the sleep key and wakes it again. |
| Held too long | The key held alone resets the headset at about 12 s: a cold reset. RAM is lost, Android starts as after a power cycle, and the app's report says "no log from the last session (cold reset)". | Hold for 3 to 6 s next time. |
| No answer, red blinking | Red fast blink: a reset is armed and happens within about 30 s. Red slow blink: a reset is wanted but there is no watchdog; a repeating pattern of white and coloured flashes is the USB diagnostic code. | Wait for the reset, or hold the power key for the long reset. |
| Android does not come back | The display stays dark after a return or reset | Hold the power key for about 12 s to reset, then start it normally. Charge the battery if it was low. Linux writes no storage but the app's volume file. |
| Heat | At 58 C battery temperature the stream or lobby stops. If a zone stays hot, or the battery passes 59 C, the headset restarts into Android on its own. | Let it cool. The retained log in the report names the reason. |
| Low battery | Below 25 % on three reads in a row the headset restarts into Android. | Charge in Android. Linux charges at 0.5 A at most. |
| After the return | Android is back | The app cleans up and, with the option on, writes a report. "Download report" copies the newest one to `/sdcard/Android/data/org.openquestvr.userspace/files/` for `adb pull` or a file manager. |

Other cases:

- The LED stays green: no SSH key was loaded. The lobby does not need it.
- The lobby does not list the server: the firewall ports above are closed, or the PC and headset are on different
  subnets ([The lobby and pairing](#the-lobby-and-pairing)).
- A launch that refuses names its reason in the status area: battery, temperature, Android still starting, no root,
  no root password.
- For a problem report, "Download report" copies the newest report. Give the Quest OS build string with it.

## Uninstall

1. In the app, press "Remove staged files". It removes the root-owned launch files in `/data/local/tmp`, which `adb`
   cannot.
2. `adb uninstall org.openquestvr.userspace`. Android deletes the app, its settings (password hash, Wi-Fi key, SSH
   host key, the copy of this headset's firmware and calibration, reports) and its folder under
   `/sdcard/Android/data/`.

The app leaves nothing else. Magisk keeps the grant in its own list. Remove it there if you want.
