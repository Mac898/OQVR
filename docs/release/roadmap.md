# Roadmap

Each release is a developer beta until 1.0. There are no dates, and the plan changes as work lands. The latest release is
[beta0.6](beta0.6.md); what works today is in the [README](../../README.md#status).

## beta0.6

Released. The [release notes](beta0.6.md) say which of these have run on a headset.

- The build system moved to Yocto.
- Steam Link beside WiVRn, and SteamVR on the headset itself (experimental).
- SteamVR imported from Valve's download, made on the headset or copied from a PC.
- A Programs menu for installed applications.
- Bluetooth headphones, gamepads and keyboards, paired from the menu.
- The system menu, and warnings inside the headset.
- A simple boundary, and a view of the room through the tracking cameras (off by default).
- Sleep when the headset is taken off.
- An optional read-write volume of 10 GiB.

## beta0.7

- Packages: parts of the system update on their own.
- The volume becomes standard, with a 40 GiB size.
- Steam's games in the Programs menu.
- Better controller tracking in fast play and with a controller held low.
- Wi-Fi and the video decoder come up at every start.
- Steam Link: fewer frames drawn for the wrong moment, and sound without the
  small delay.

## beta0.8

- Charging above 0.5 A.
- Deep sleep that lasts for days, and lower power use.
- Motion smoothing for applications below the display's rate.
- More work moved to the display hardware and the DSPs.
- Pairing new controllers.

## beta0.9

- Hand tracking.
- A boundary the user draws.
- Passthrough on by default.
- The floor height found automatically.

## beta1.0

- Installing and updating for people who are not developers. The app stays one signed package without network access,
  and the user chooses when to update.
- Fixes and polish across the stack.

## Also open

- New frames per second in SteamVR.
- Steam Link: the stream's colours under an overlay of the headset's SteamVR, and reconnecting without a restart on the PC.
- H.264 without picture artefacts.
- Streaming over IPv6.
- Other headsets ([README](../../README.md#hardware)).
