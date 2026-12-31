# userspace/

The VR programs that run on the headset: patches on upstream projects, this project's own tools and their start
scripts. `meta-oqvr` builds each with a recipe of its own ([docs/building.md](../docs/building.md)), and the
headset installs them as packages into `/opt/oqvr` ([how](../rootfs/README.md#programs-as-packages)).

| Directory | What it holds | State |
|---|---|---|
| [turnip/](turnip/README.md) | the Vulkan driver for the Adreno 650 (Mesa) | works |
| [monado/](monado/README.md) | the OpenXR runtime with the Quest 2 driver, the panel output, the system menu and the SteamVR driver | works with limits |
| [slam/](slam/README.md) | 6DoF head tracking (Basalt) and the calibration check | works |
| [wivrn/](wivrn/README.md) | the WiVRn streaming client and the lobby | works with limits |
| [wayvr/](wayvr/README.md) | the overlay with a watch, a keyboard and windows | experimental |
| [steamlink/](steamlink/README.md) | the user's own SteamVR on the headset, and Steam Link | experimental |
| [games/](games/README.md) | Beat Saber on the headset through Proton | never run |
| [hands/](hands/README.md) | the user's own download of the hand-tracking models | never run |
| [sound/](sound/README.md) | the speaker's limiters and tuning | works; tuned by ear |
| [ssh/](ssh/README.md) | SSH over Wi-Fi and the network filter | works |
| [netguard/](netguard/README.md) | keeps Steam, games and SteamVR from the USB root shell | works |
| [oqvr-update/](oqvr-update/README.md) | the menu's check for a newer release | works |
| [oqvr-usb/](oqvr-usb/README.md) | the USB interface for the web installer | never run on a headset |
| [oqvr-files/](oqvr-files/README.md) | your shared folder in the PC's file manager, by the menu's "Connect to PC" | never run on a headset |
| [oqvr-cam/](oqvr-cam/README.md) | tracking camera tool | works |
| [oqvr-ctrllink/](oqvr-ctrllink/README.md) | Touch controller tool | works |
| [oqvr-gpu/](oqvr-gpu/README.md), [oqvr-vdec/](oqvr-vdec/README.md) | test tools for the GPU and the video decoder | works |

## How they run together

Two processes hold the VR stack:

- **`monado-service`** reads the sensors, tracks the head and the controllers, and is the only program that drives the
  panel. Every VR application is a client of it, so several can run at once: a game, WayVR over it, SteamVR through its
  driver.
- **`wivrn-client`** is the lobby and the stream, and the service's first client.

At boot `/opt/oqvr/lobby` ([wivrn/lobby](wivrn/lobby)) puts the user's settings and calibration in place and runs
`oqvr-wv-run`, which starts the service, then the client, then WayVR.

To run your own OpenXR application instead, start the service alone and point the application at it:

```sh
oqvr-client start /opt/oqvr/lobby service
export XR_RUNTIME_JSON=/opt/oqvr/monado-svc/share/openxr_monado.json XDG_RUNTIME_DIR=/tmp/oqvr/wv-cache
your-application
oqvr-client stop
```

Only one runtime can drive the panel; a second one is refused. Starting through `oqvr-client` lets the heat limits and
the power key stop the service like any other client.
