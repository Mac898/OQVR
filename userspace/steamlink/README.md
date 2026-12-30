<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# steamlink/

Runs the user's own arm64 SteamVR on the headset, and Steam Link, which streams from SteamVR on a PC.

- SteamVR on the headset runs and shows its test scene.
- Steam Link streams from a PC, and has been used worn with Beat Saber, SUPERHOT VR and Half-Life: Alyx.

SteamVR is never part of a build or a release: the app or you make an image of your own copy. The files here are in the root image
only when it was built with `OQVR_STEAMLINK=1` ([meta-oqvr/](../../meta-oqvr/README.md#options)), which is off by default.

## How it works

SteamVR is an ordinary client of [Monado's service](../monado/README.md), which alone drives the panel. A Vulkan layer of
our SteamVR driver gives SteamVR's compositor a pretend display and passes each finished frame to Monado, which corrects
it for the lenses and shows it.

SteamVR runs as a user of its own, `steamvr`, in a sandbox: no privileges, only the GPU as a device, and no network except
in a Steam Link run. The image is mounted read-only and refused if it contains the Steam Frame's own drivers or
any firmware. SteamVR's settings and logs live in RAM (`/run/oqvr-steamvr`).

| File | What |
|---|---|
| `oqvr-steamvr` | the launcher. Its header describes every command and switch |
| `oqvr-steamlink.service`, `oqvr-vr@.service`, `oqvr-lobby-back.service` | a session started from the menu, a VR program in the lobby's place, and the lobby again afterwards |
| `oqvr-steamvr*.service`, `*.conf` | the units: the image, SteamVR, Steam Link's client, CPU placement; the sandbox and Steam Link's network |
| `steamvr.vrsettings` | SteamVR's settings, copied in at each start |
| `oqvr-linknet.c` | a small library loaded into Steam Link's client that works around faults between it, the network and the video decoder |
| `oqvr-frames.cpp`, `oqvr-readout` | measuring: frames made and shown, CPU and GPU load |
| `oqvr-colours.cpp`, `oqvr-marker.c` | measuring: known colours in the view, and SteamVR's own trace lines |
| `vrdevice_path` | tells Steam Link where the video decoder is |

## Making the image

The app makes it on the headset from Valve's download ([user guide](../../docs/user-guide.md#get-steamvr)). To make one on
the PC instead, take an unpacked system that holds your arm64 SteamVR at `opt/steamvr` and pack what SteamVR needs. Leave out
the Steam Frame's drivers (`drivers/cv`, `frame_hmd`, `deckard`, `frame_controller`), its camera, eye-tracking and
microphone helpers, and all firmware.

```sh
meta-oqvr/scripts/oqvr-needed-check --root <root image>.squashfs <steamvr tree>   # are all libraries there?
mksquashfs <tree> addon.sqfs -noappend -all-root -no-xattrs -mkfs-time 0 -all-time 0
sha256sum addon.sqfs > addon.sqfs.sha256
```

Then import it in the app ([the add-on image](../../apk/README.md#the-add-on-image)).

## SteamVR on the headset

From a shell on the headset:

```sh
oqvr-client start oqvr-steamvr service   # Monado's service, with a second socket for SteamVR
oqvr-steamvr test 60                     # SteamVR with a test application for 60 s, with frame rates and load
oqvr-steamvr start                       # or SteamVR alone, until
oqvr-steamvr stop
oqvr-client stop
```

However SteamVR ends, the lobby comes back and says why, except after a stop for heat or battery, during a sleep, or on the way
back to Android. `oqvr-client start oqvr-steamvr service stay` keeps the service between runs instead.

`oqvr-steamvr service noscanout` saves 113 MB of RAM, but then `OVRD_DISPLAY_SCANOUT` cannot be used.
`oqvr-steamvr xrtest 60` runs an OpenXR test application on the service without SteamVR, to compare. `oqvr-steamvr status`
only reads. For a SteamVR program that ends without a reason, add `trace` to `test` or `start`.

Switches are arguments of `start`, `test` and `link`, such as `oqvr-steamvr test 60 OVRD_DISPLAY_HZ=72`. The ones worth
trying:

| Switch | Default | Effect |
|---|---|---|
| `OVRD_DISPLAY_HZ` | 120 | 90 or 72: SteamVR and its application run slower, the panel stays at 120 Hz |
| `OVRD_DISPLAY_APP_SCALE` | `auto` | the size applications render at, 50 to 100 % |
| `OVRD_DISPLAY_SCANOUT` | 0 | 1: SteamVR renders the panel's own buffers: less GPU work, but a late frame is not turned to the head's newest pose. After moving the lens slider, start SteamVR again |
| `OVRD_DISPLAY_VIDEO_SHADER` | 0 (1 in `link` with `SCANOUT=1`) | 1: a stream is turned into RGB and through the lenses in one pass, by a shader of this project, over the shaders of one SteamVR version. With others `link` says so and takes two passes. On a table a stream took about a quarter less GPU work than in two passes. Not worn yet |
| `OVRD_DISPLAY_VIDEO_CULL` | 0 | 1: the black corners outside the stream's view are not drawn, while the dashboard is closed. Only with `VIDEO_SHADER=1`. In a stream on a table they were drawn all the same, as the display was not known to be black before |
| `OVRD_DISPLAY_VIDEO_PAIRS` | 0 | 1: red and blue of a stream are read once for two neighbouring pixels: less GPU work, red and blue detail a little coarser. Only with `VIDEO_SHADER=1`. Not run on a headset yet |
| `OVRD_DISPLAY_TENBIT` | 0 | 1: the GPU driver reads Steam Link's 10-bit pictures, for `"10bit": true` on the PC. Without it a 10-bit stream is shown wrong. Not run on a headset yet |
| `OVRD_DISPLAY_FACET` | 0 (1 in `link`) | 1: SteamVR's tiled renderer. With 0 a stream's picture changes only every 16th refresh |
| `OVRD_DISPLAY_MISS_LOG` | 0 | 1: a line for every refresh a frame missed, in `logs/display_misses.txt` |
| `OVRD_DISPLAY_STANDBY` | 1 | 0: SteamVR does not go into standby when the headset lies still |
| `OVRD_DISPLAY_COLOURS` | 0 | for measuring: 1 shows known colours, `mark` a white bar that stays in the room |

`OQVR_DISPLAY_IPC_RT=1` in the environment of `service` gives the two threads that serve SteamVR's display real-time
priority. It is off by default and has not run on a headset.

### Frame rates

In 60 s tests at 120 Hz SteamVR's compositor presented 115 to 118 frames per second, but the test application delivered
fewer new ones; the rest repeat an earlier frame with a newer head pose. (observed)

| Test application | New frames per second |
|---|---|
| light scene at the size SteamVR picks | 36 to 40 |
| half the width and height | 55 to 83 |
| the same, with `OVRD_DISPLAY_SCANOUT=1` | 105 not worn, 94 worn |
| `xrtest`, without SteamVR, at full size | 120 |

The GPU is the limit: the light scene and SteamVR's compositor together take longer than one refresh.

## Steam Link

What was run, without wearing the headset: in the first streams, of 20, 60 and 300 s, about 120 frames per second were made, sent and decoded
until SteamVR on the PC went into standby, 14 to 19 s into each. In a simulated turn of the head, a
stream's picture now trails it by about 1 ms, like a scene drawn on the headset. It was 56 ms before `link` used the tiled
renderer. (observed)

On the PC, once:

1. Close SteamVR. In `steamvr.vrsettings` (in Steam's `config` directory) add, keeping any keys the section already has:
   `"driver_vrlink": { "reqEncMode": "open", "10bit": false }`. **In open mode the stream is not encrypted and any device
   on the network can connect without a key.** Use it on a trusted home network only, and remove the key again
   afterwards. It is needed because the headset has no Steam client that could pair.
2. For 120 Hz, set SteamVR's refresh rate to 120.
3. Let UDP port 10400 in through the PC's firewall, from the local network.
4. If the PC has two network cards in the same network, its answer may come from an address the headset does not accept.
   Disconnect one, or set the sysctls `net.ipv4.conf.all.arp_ignore=1` and `net.ipv4.conf.all.arp_announce=2`.

For each run, start SteamVR on the PC and leave its window open. You can connect again to a SteamVR that is still running.
Then, on the headset with Wi-Fi up:

```sh
oqvr-client start oqvr-steamvr service
oqvr-steamvr link 192.168.1.20 30           # the PC's address, for 30 s: does it connect?
oqvr-steamvr link 192.168.1.20 300 speaker  # longer, with sound
```

- The system menu's **Steam Link** does the same without a shell, with the PC set in the menu or the app. While the PC sends no
  video, `/run/oqvr-steamvr.stream` says so, the menu shows what to check, and the client is started again when it gives up
  or the PC's address changes.
- `oqvr-find-pcs` looks for PCs that announce a WiVRn server (mDNS). SteamVR announces nothing.
- **If the picture freezes and does not come back within 15 s,** SteamVR on the PC has stopped sending, which it does now
  and then; restart it there. A stream from the system menu connects again by itself. `link` ends, as it is the
  connection test.
- `link` prints the client's log, the traffic, the decoder's work and the frame rates. If the headset sent nothing, the
  fault is not on the PC.
- The PC may be on another subnet if the router passes UDP 10400 both ways without changing addresses.
- Sound is off unless you add `speaker`, `headphone` or `bluetooth`. The microphone is never offered, because it would go
  over the network unencrypted.
- With `speaker` or `headphone`, `link` ends with the sound card's delay and whether it ran dry between two readings.
  The card holds 20 ms. `OQVR_STEAMVR_LINK_PERIOD=240` does not shorten that: the card's driver takes only multiples of
  480 frames.
- The PC sees Quest 2 Touch controllers; with `controllers=frame`, Steam Frame controllers. The left menu button opens the
  PC's dashboard, and the right Meta button stays the headset's.
- The PC is told when a controller's position is lost. A floor set in the lobby holds in the stream.
- **Known fault:** in about 1 of 75 starts of Linux the video decoder does not come up, and `link` refuses with "no video decoder
  node". Start Linux again.
- **Known fault:** while an overlay of the headset's own SteamVR is shown, the stream's colours are wrong (magenta and green).
  The PC's own menu is part of the stream and is not affected.
- During a Steam Link run SteamVR can reach the internet. The network filter still lets nobody connect to it, and
  `link` refuses to start while the USB root shell is [unguarded](../netguard/README.md).
