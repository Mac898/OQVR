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

- Updates from the menu in the headset: signed packages, updated one by one or all together.
- The volume becomes standard, with a 40 GiB size.
- Linux started without Android on headsets with an unlocked bootloader, installed from a web page.
- Steam Link: less delay and GPU work, sound without the small delay, 10-bit colour, right colours under an overlay of the
  headset's SteamVR, and reconnecting without a restart on the PC.
- Steam Link: a clear message while it waits for the PC, and the PC's address set in the headset.
- An easier start: a faster SteamVR import, a boot screen you can read, and Wi-Fi networks joined from Linux, with WPA3, open
  and enterprise ones.
- Controllers that point where they should, and better tracking in fast play and with a controller held low.
- Charging in Linux as fast as in Android.
- Steam's games in the Programs menu.
- Tested on a headset: the view of the room, Bluetooth keyboards and mice, 90 and 72 Hz, and system suspend.

## beta0.8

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
- H.264 without picture artefacts.
- Streaming over IPv6.
- Other headsets ([README](../../README.md#hardware)).
