<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# games/

Runs a Windows VR game, Beat Saber, on the headset itself. **Written, never built into a release or run on a headset.**

- [bs-arm64](https://github.com/DaVarga/bs-arm64) turns the PC game into a Windows ARM64 program.
- [GE-Proton](https://github.com/GloriousEggroll/proton-ge-custom) for aarch64 runs it on Turnip, with OpenXR through
  Monado's service.
- Valve's own arm64 Steam client serves the Steam API. It uses your own Steam account and purchase; there is no
  emulator and no ownership bypass.

Unofficial, not affiliated with Valve, Beat Games or GloriousEggroll. The Steam window and the game's desktop window show
in [WayVR](../wayvr/README.md).

The programs come as a separate read-only games image, built with `OQVR_GAMES=1`, that lives on the app's
[read-write volume](../../docs/user-guide.md#the-read-write-volume) with the game and its saves. GE-Proton, the Steam
client and the game itself are never part of a build: they are fetched on the headset, checked by size and sha256. The
image and the GE-Proton release it names (`proton.pin`) belong together.

| File | What |
|---|---|
| `oqvr-games` | the launcher in the root image; its header describes commands, settings and storage |
| `oqvr-games-*.service`, `oqvr-games-sandbox.conf` | the units: a user of its own without privileges, only the GPU as a device, network for Steam. They do not start while the USB root shell is [unguarded](../netguard/README.md) |
| `oqvr-games-pad.conf`, `70-oqvr-pad.rules` | let the game and the Steam client open a connected gamepad, and no other input device |
| `oqvr-games-run`, `steam-fetch`, `proton-fetch`, `game-settings` | what runs inside the games image |

## Running it

Copy the release's `oqvr-games-image-quest2.rootfs.squashfs` to the headset as `/tmp/games.sqfs`, with its `sha256sum` line
as `/tmp/games.sqfs.sha256`. Then, on the headset:

```sh
oqvr-games install-image /tmp/games.sqfs   # once per image: onto the volume
oqvr-games fetch                           # once: the Steam client and GE-Proton
oqvr-client start oqvr-games service       # Monado's service and WayVR
oqvr-games login                           # once: Steam's window (open WayVR with a double press of Y)
oqvr-games stop
oqvr-games start                           # the game
oqvr-games stop
oqvr-client stop
```

Installing the game with DepotDownloader and bs-arm64's installer is a separate step that the launcher does not do yet.

Settings are environment variables of `service` and `start`: `OQVR_GAMES_RATE` (72, 90 or 120 frames per second, default
72), `OQVR_GAMES_SCALE` (render size in percent, default 75), `OQVR_GAMES_MODS` (1 loads mods), `OQVR_GAMES_INSTANCE`
(the game's folder) and `OQVR_GAMES_WINDOW` (`wayland` or `x11`).

A game reads a gamepad itself: Steam Input's virtual pad needs `/dev/uinput`, which the sandbox does not have.

The game is heard only with the app's sound setting on "Bluetooth": on the headphones while they are connected, else on
the speaker.
