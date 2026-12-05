# OQVR Beta v0.5

Released 5 December 2026.

The first public beta. It is for developers: it needs a rooted Android on the headset and a PC that runs a WiVRn
server. Read [safety.md](safety.md) first.

## Safety for users

- Nothing is written to the headset's storage, its MCU or radio firmware, or the charger and gauge settings. Linux
  runs from RAM.
- Heat or a low battery ends a session: the stream stops, and if the condition stays the headset restarts into
  Android ([Recovery](#recovery)). Charging with Linux running is capped at 0.5 A and can be less than the load.
- A launch that fails at the jump restarts the headset into Android.
- The USB debug shell is a root shell with no password on the USB cable's network link only (`10.42.0.2`, never on
  Wi-Fi). It is off by default. Turn it on in the app's options ("USB debug shell on Linux") only when you need
  it: anyone who can reach that link then has root on the headset. The way back to Android does not depend on it.
  SSH over Wi-Fi needs a key you loaded or the root password you set.
- [safety.md](safety.md) is the developer hazard list.

## What is in it

- A Linux 6.18 kernel with the Quest 2 device tree and the patch series in [kernel/](../kernel/README.md), and the
  initramfs and root image it runs from. Everything is in RAM; nothing is written to the headset's storage.
- The Android app that launches Linux ([apk/](../apk/README.md)): options, the Wi-Fi network and root password for
  Linux, an optional SSH key, the version check, the launch, and a report after the return. The app needs root
  through Magisk and has no network permission.
- Start-up without a PC: the app starts Linux, which joins the Wi-Fi network, starts SSH if a key was given and
  starts the WiVRn lobby. The lobby finds the PC over mDNS.
- The power key puts the headset to sleep and wakes it. A hold of 3 to 6 s returns to Android
  ([initramfs.md](initramfs.md)).
- The return to Android is a warm reset; the app cleans up and writes a report when Android is back.
- OpenXR through Monado: 6DoF head tracking from the tracking cameras and the IMU, recentre, floor height and a
  boundary, at 120 Hz.
- Streaming from a PC with WiVRn: HEVC decoded in hardware at 120 fps, audio and microphone.
- Controllers: orientation and inputs, also in the lobby (to point at a server and type the PIN). 6DoF position from
  their LEDs is experimental; in the lobby it is in progress. The orientation is predicted to the time the
  application asks for, tracking holds through fast swings, and vibration keeps every pulse an application asks
  for.
- The compositor runs off the prime core (CPU 7 stays free for applications), with utilisation clamps per
  real-time thread ([userspace/monado/README.md](../userspace/monado/README.md)).
- The hardware in the [support table](../README.md#status).

## Install

Before you start:

- Magisk root on the headset already. The app never installs or changes it, and this project does not cover how
  to get it; the FreeXR community (the FreeXR Discord) does.
- Developer mode and USB debugging. Developer mode needs a developer organisation on a Meta account (created on
  Meta's developer site) and the headset's toggle in the Meta phone app, under the headset's developer mode
  settings. Connect the headset to the PC by USB; in the headset an "Allow USB debugging" prompt appears. Accept
  it (and tick "always allow" for that PC). Meta's own documentation describes both steps.
- `adb` on the PC. To check the signer of the APK, also `apksigner` (the Debian and Ubuntu package of that name).
- A WPA2-personal Wi-Fi network for Linux. WPA3, open and enterprise networks do not work.
- Controllers paired in Android beforehand. Linux has no Bluetooth and uses the pairing the controllers already
  hold.
- Battery at least 40 % and at most 42 C: the launch refuses otherwise.

Install and launch:

1. Install the app from the PC with `apk/install.sh open-quest-vr.apk` (`--replace` first uninstalls an app signed
   with another key and deletes its settings). It runs `adb install` and checks that the installed file is the
   one given ([apk/README.md](../apk/README.md#installing)).
2. Open the app. Apps that do not come from the store are listed under "Unknown sources" in the headset's
   library. The app is called open-quest-vr. Grant root in Magisk's
   prompt (the "Ask Magisk for root" button asks again).
3. Set the root password. An empty field makes 12 random digits, shown once in a dialog with a Copy button. It
   is not shown again and the app keeps only its hash; copy it before closing the dialog.
4. Set the Wi-Fi network (type it, or pick one of Android's saved WPA2 networks). Optionally load an
   ssh-ed25519 public key for SSH.
5. Press Launch. With the default options Android's Wi-Fi goes off for the session and comes back on after the
   return. Linux joins the network you set; do not expect Android's Wi-Fi during the session.

The release APK is shared on the FreeXR Discord to start with.
Check that its signing certificate's sha256 is `84ec458169aadca424399243358f8142628ee662db3f658fd580acf1a727b7a4`
before installing (`apksigner verify --print-certs <apk>`); `apk/install.sh` then checks that the headset installed
exactly that file.

Tested with:

- Quest OS on Android 14, build `UP1A.231005.007.A1` (`52056330088900150`), kernel
  `4.19.325-cip124-st8-gca1c761b6064`.
- Magisk v30.7 (30700).

The app carries one loader and helper pair per Android kernel group, for Quest OS v76 through v2.10. It picks the one
that matches the headset's kernel, and the loader checks the kernel before it changes anything: a kernel it does
not fit is refused, and nothing is written. Only the build above is tested. Every other build in that range is
unverified: the app warns and still lets you launch. Quest OS v74 and older are unsupported. If a launch fails at
the jump instead, the headset restarts into Android. If you run another build, please report its build string and
the app's report on the FreeXR Discord.

The loader is [quest-kexec](https://github.com/Mac898/quest-kexec).

## Uninstall

1. In the app, press "Remove staged files". It removes root-owned launch files in `/data/local/tmp` that `adb`
   cannot.
2. `adb uninstall org.openquestvr.userspace`. Android deletes the app, its settings (password hash, Wi-Fi key, SSH
   host key, the copy of this headset's firmware and calibration, reports) and its folder under
   `/sdcard/Android/data/`.

The app leaves nothing else. Magisk keeps the grant in its own list; remove it there if you want.

## On the PC

A WiVRn server built from the commit the client patches apply to, with the series applied. The server patches are
0012, 0013 and 0020-0023; the others change the client only and apply to the same tree
([userspace/wivrn/README.md](../userspace/wivrn/README.md)). A prebuilt server is not offered yet. With them the
server keeps its session while the headset sleeps, makes the headset's speaker the PC's default output while it is
connected, and plans display times with less wait for a decoder with a long tail.

```sh
git clone https://github.com/WiVRn/WiVRn.git
cd WiVRn
git checkout ea57db02f4ad5cfcd7d05d5e6d29fdd17faacdfe
while read p; do git apply /path/to/open-quest-vr/userspace/wivrn/patches/$p; done \
    < /path/to/open-quest-vr/userspace/wivrn/patches/series
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DWIVRN_BUILD_CLIENT=OFF -DWIVRN_BUILD_SERVER=ON \
    -DWIVRN_BUILD_DASHBOARD=OFF -DWIVRN_BUILD_WIVRNCTL=ON
cmake --build build
```

The build dependencies (encoders, PipeWire, Avahi, Vulkan and so on) are those listed in WiVRn's own documentation
for this commit (v26.9-124).

- **Firewall.** Open 9757 TCP and UDP for the server's stream, and UDP 5353 for mDNS, which is how the lobby finds the
  server (the server announces itself through Avahi). The headset has IPv4 only.
- **HEVC.** The headset decodes HEVC cleanly; H.264 shows artefacts. The client offers HEVC by default, and a
  server without a codec in its `config.json` takes it on hardware that encodes it. A server config that sets
  `h264`, or an encoder without HEVC (such as `x264`), gives H.264. `OQVR_STREAM_CODEC=h264` in
  [userspace/wivrn/wivrn-run](../userspace/wivrn/wivrn-run) is the opt-out for a shell-started client.

### Pairing

The lobby finds the PC over mDNS on the Wi-Fi network; the PC and the headset must be on the same link. Pair once:

1. Run `wivrnctl pair` on the PC. It prints a six-digit PIN and opens pairing for 2 minutes (`-d MINUTES` for longer).
2. In the lobby, pick the server and type the PIN on the keypad with the controllers.

The app makes the headset's key once and gives it to Linux on every launch, so the PC knows the headset on later boots
and they connect without a PIN. `wivrnctl list-paired` lists the paired headsets. "Forget pairing" in the app makes a
new key; the PC then asks for a PIN again (`wivrnctl unpair` drops the old entry). The key is never shown or logged,
and the app's report redacts it.

The lobby's controllers are on by default (the app's "Controllers in the lobby" option) and give orientation and
buttons only. A server on another subnet is not listed by mDNS; connect to it from a shell on the headset with
`wivrn/bin/wivrn-run OPTICS connect HOST` ([userspace/wivrn/README.md](../userspace/wivrn/README.md)). On a network you trust,
`wivrn-server --no-encrypt` needs no PIN.

## What success looks like

The front LED ([led-diag-code.md](led-diag-code.md), [initramfs.md](initramfs.md)):

| LED | Meaning |
|---|---|
| blue heartbeat | the kernel is alive |
| red solid | the init is running and waits for the USB controller |
| green solid | the USB gadget is bound; green heartbeat once a PC has configured it |
| white solid | Linux is up: the SSH server runs, and the USB shell too if you turned it on |

White needs an SSH server, so without a loaded SSH key the LED stays green. The lobby does not depend on it.

On the headset, the WiVRn lobby appears on the display after the LED has left red. With the server running, the
lobby lists it. After pairing, the server's log shows the connection and `wivrnctl list-paired` shows the headset.

## Recovery

| Situation | What it looks like | What to do |
|---|---|---|
| Back to Android | Linux is running | Hold the power key for 3 to 6 s. The LED blinks green fast from 3 s and the display blinks once; release. Android starts again. A short press is the sleep key and wakes it again. |
| Held too long | The key held alone resets the headset at about 12 s: a cold reset. RAM is lost, Android starts as after a power cycle, and the app's report says "no log from the last session (cold reset)". | Hold for 3 to 6 s next time. |
| No answer, red blinking | Red fast blink: a reset is armed and happens within about 30 s. Red slow blink: a reset is wanted but there is no watchdog; a repeating pattern of white and coloured flashes is the USB diagnostic code. | Wait for the reset, or hold the power key for the long reset. |
| Android does not come back | The display stays dark after a return or reset | Hold the power key for about 12 s to reset, then start it normally. Charge the battery if it was low. The storage was never written by Linux. |
| Heat | At 58 C battery temperature the stream or lobby stops. If a zone stays hot, or the battery passes 59 C, the headset restarts into Android on its own. | Let it cool. The retained log in the report names the reason. |
| Low battery | Below 25 % on three reads in a row the headset restarts into Android. | Charge in Android; Linux charges at 0.5 A at most. |
| After the return | Android is back | The app cleans up and, with the option on, writes a report. "Download report" copies the newest one to `/sdcard/Android/data/org.openquestvr.userspace/files/` for `adb pull` or a file manager ([apk/README.md](../apk/README.md#the-report)). Reports have addresses, network names and secrets removed. |

## Measured

- Latency against the stock system, submit to photon: +1.67 ms with Linux. The measurement could not separate this
  from the stock system's value.
- A 20-minute run on a table: highest temperature 68.9 C, no frames lost.
- The lobby and apps are paced at 120 Hz; HEVC streams at 120 fps decode clean.
- Heat: with HEVC at 130 Mbit/s the hottest CPU zone reaches 79 C; with head tracking on while streaming it reaches
  85 to 88 C, and the monitor stops the session at the 85 C zone limit. Whether a 20-minute streaming session with
  head tracking fits within that is not known.

## Known issues and limits

- The panel has one mode, 120 Hz. Applications can run at 60 or 40 fps under the 120 Hz compositor.
- The GPU has no preemption beyond level 0. A client that needs more than about 3 ms of GPU time per frame makes the
  compositor miss refreshes.
- H.264 decode shows picture artefacts.
- Heat limits long streaming sessions, most with head tracking on. The monitor stops the client at 58 C battery
  temperature and returns to Android on sustained heat ([booting.md](booting.md)).
- Controller position tracking is experimental and is weak when a controller is close to the headset. Orientation
  does not depend on it.
- Controller haptics are off by default.
- Bluetooth is not enabled, so there is no controller pairing and no Bluetooth audio.
- There is no IPv6; streaming uses IPv4.
- Charging with Linux running is capped at 0.5 A and can be less than the load, so the battery can still drain.
- A thin line in the stream can shimmer or show gaps.
