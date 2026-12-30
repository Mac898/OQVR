# wivrn

The [WiVRn](https://github.com/WiVRn/WiVRn) client as a native Linux program: the headset's lobby and the stream from a
PC. It is a client of [Monado's service](../monado/README.md). The video core decodes the picture (FFmpeg on the CPU is
the fallback), and sound goes through ALSA. For use from the app, see the
[user guide](../../docs/user-guide.md#the-lobby-and-pairing).

| File | What |
|---|---|
| `lobby` | what the headset starts at boot: puts the user's settings and calibration in place, then runs `oqvr-wv-run` |
| `oqvr-wv-run` | starts the service, then the client. Its header lists every setting |
| `oqvr-wivrn-sandbox.conf`, `oqvr-wivrn.rules`, `oqvr-wivrn-sysctl.conf` | [the client's sandbox](#the-clients-sandbox) |
| `oqvr-vol` | the volume while the client runs |
| `oqvr-wv-decbench.c` | a benchmark of software decoding |
| `server-build.sh` | builds the PC's server from the same source |
| `patches/` | 45 patches on WiVRn v26.11, GPL-3.0-or-later; [PATCHES.md](PATCHES.md) lists them with their switches |

The patches make the client run without Android, decode through V4L2, play through ALSA and recover from late and lost
frames. Some change only the PC server ([building it](../../docs/building.md#5-the-pc-server)). The recipe
`meta-oqvr/recipes-oqvr/oqvr-wivrn` pins the upstream commit and builds the bundle.

No patch changes the protocol, so the client should also work with a stock v26.11 server. The move to v26.11, the sandbox and
the forwarding of input devices have not run on a headset yet; the version before them has.

## Running it by hand

From a shell on the headset:

```sh
/tmp/oqvr/wv/bin/oqvr-wv-run lobby [SECONDS]          # the lobby; finds servers by itself
/tmp/oqvr/wv/bin/oqvr-wv-run connect HOST [SECONDS]   # stream from the server at HOST
/tmp/oqvr/wv/bin/oqvr-wv-run service [SECONDS]        # Monado's service without the client
/tmp/oqvr/wv/bin/oqvr-wv-run decoders                 # list the video decoders
```

Only one of them can run at a time. SIGTERM or Ctrl-C ends a run cleanly. The settings are environment variables:

| Variable | Default | Meaning |
|---|---|---|
| `OQVR_WV_CODEC` | `h265` | `h264` shows picture artefacts |
| `OQVR_WV_MBPS` | 130 | bitrate in Mbit/s |
| `OQVR_WV_HZ` | `panel` | refresh rate asked of the server: `72`, `90`, `120` or `auto` |
| `OQVR_WV_AUDIO` | `off` | `speaker`, `headphone` or `bluetooth` |
| `OQVR_WV_MIC` | `off` | `on` offers the microphone, open only while the PC uses it |
| `OQVR_WV_SLAM` | 0 | 1 for 6DoF head tracking |
| `OQVR_CTRL_ENABLE`, `OQVR_CTRL_6DOF` | 0 | the controllers, and their position |
| `OQVR_CTRL_HAPTICS` | 0 | 1 passes the application's vibration on |
| `OQVR_WV_PIN` | none | the server's pairing PIN |

`oqvr-vol up` and `down` (3 dB) and `set DB` (steps of 0.75 dB) change the volume during a run, also that of Bluetooth headphones while they play. `mute` and `unmute` are for the lock.
The level last set for the speaker and for wired headphones is where the next run or Steam Link stream starts; without
one it is -15 dB on the speaker and -12 dB on headphones. It is kept in `/var/lib/oqvr/level`: across sessions with the
read-write volume, else until the return to Android.

In the headset's sleep the client ends and the service stays loaded in an idle mode: display, cameras, tracking and the
sensor hub stop ([sleep](../../initramfs/README.md#sleep)).

## The client's sandbox

The client reads what the network sends, so it does not run as root. `oqvr-wv-run` starts it as the user `wivrn` in the unit
`oqvr-wivrn.service`, with no capabilities, a read-only system and only these devices: the GPU, the video decoder, the
playback side of the sound card, keyboards and mice connected to the headset, and the microphone when it is on. It cannot
open the display, the cameras or the sensor hub.

If the client does not start, `journalctl -u oqvr-wivrn.service` has the reason. `OQVR_WV_SANDBOX=0` runs it as root instead.

## Keyboards, mice and gamepads

What is [paired with the headset](../../rootfs/README.md#bluetooth) goes to the PC during a stream, **also what you type**.
OpenXR programs there get a gamepad without a setting. For everything else the server makes input devices on the PC, if its
configuration has `"hid-forwarding": true` and it may write to `/dev/uinput`. The client's Devices page turns each kind off.
