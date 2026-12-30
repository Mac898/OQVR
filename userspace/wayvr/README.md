<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# wayvr

[WayVR](https://github.com/wayvr-org/wayvr) is an overlay over the lobby or a game: a watch, a keyboard, a dashboard and
windows for Linux programs, which it runs in a Wayland compositor of its own. The headset has no desktop, so this build
has no screen capture. It joins Monado's service as an overlay client.

The lobby starts it hidden. Open it with a double press of Y on the left controller, or from the watch that shows when
you look at your left wrist. Programs on its autostart list start when you first open it. The setting `wayvr` = `off`
leaves it out, and a build with `OQVR_WAYVR=0` has none.

| File | What |
|---|---|
| `oqvr-wayvr.service`, `oqvr-wayvr` | the unit and its start script, whose header lists the switches |
| `oqvr-open.c` | starts an installed program by its name from inside the sandbox |
| `oqvr-wayvr-show.c` | opens WayVR on its list of programs, for the system menu |
| `conf.d/50-headset.yaml` | the headset's defaults, copied in at every start |
| `patches/` | the series on the upstream release; GPL-3.0-or-later |

WayVR runs as a user of its own in a sandbox: the GPU, Monado's socket and its own files, no other device and no network.
Programs it starts itself stay in there. A program of an [installed package](../../rootfs/README.md#programs-as-packages) runs outside it as
another user; only its name leaves the sandbox. The sandbox has not run on a headset yet.

Its configuration is kept in `/var/lib/oqvr/wayvr`: across sessions with the read-write volume, else until the return to
Android. Changes made in VR go into files of their own, so a new release's defaults still apply. The recipe is
`meta-oqvr/recipes-oqvr/oqvr-wayvr`.
